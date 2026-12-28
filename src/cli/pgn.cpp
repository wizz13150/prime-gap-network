// `pgn` and `pgn-headless` (cli/command_name.h): they ask the Horizon without a window that runs for this user
// (src/app/horizon_commands.h) and print the answer; it mines nothing, opens no wallet and listens to nothing.
#include "app/horizon_ui_lease.h"
#include "app/horizon_user_paths.h"
#include "app/pgn_command.h"
#ifndef PGN_HEADLESS_COMMAND
#include "cli/dashboard.h"
#endif
#include "cli/command_name.h"
#include "cli/link.h"
#ifdef PGN_HEADLESS_COMMAND
#include "cli/service.h"
#endif
#include "cli/setup.h"
#include "cli/state.h"
#include "diagnostics/timeline.h"
#include "update/mining_requested_marker.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QProcess>
#include <QThread>
#include <cstdio>
#ifdef Q_OS_WIN
#include <cwchar>
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#else
#include <csignal>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace {
using namespace pgn;

enum Exit { Done = 0, Refused = 1, Usage = 2, NotRunning = 3 };

#ifdef PGN_HEADLESS_COMMAND
constexpr auto Help =
R"(pgn-headless: Prime Gap Network on a computer without a screen

  pgn-headless setup             the first questions: Full Node or Light Miner, name, mining
  pgn-headless open              start the miner and the node, in the background
  pgn-headless service install   start them with the computer (Windows sign-in, or systemd user session)
  pgn-headless service remove    stop starting them with the computer
  pgn-headless status            node, tickets, wallet and cards
  pgn-headless cards             the graphics cards and what they do
  pgn-headless start [card]      start mining, on every card or on one
  pgn-headless stop [card]       stop after the current ticket: nothing is lost
  pgn-headless address           the public address that mining pays to
  pgn-headless log               the latest events (-n 50: the last 50)
  pgn-headless update            is there a new version? (pgn-headless update install: take it)
  pgn-headless link              link this computer with another of yours (also: list, allow, remove, off, on)
  pgn-headless backup [folder]   save a checked copy of the wallet
  pgn-headless corpus            the extra corpus: every large gap, for research (corpus on [folder], corpus off)
  pgn-headless quit              close the miner and the node properly
  pgn-headless version

A card is its number in `pgn-headless cards`, or a part of its name.
--json gives the answer of status, cards, log, corpus, update and link list to a script.
Exit codes: 0 done, 1 refused, 2 unknown command, 3 not running.
)";
#else
constexpr auto Help =
R"(pgn: Prime Gap Network in a terminal

  pgn                   the live screen: cards, gaps, wallet, and a menu for the mouse or the keys
  pgn setup             the first questions: Full Node or Light Miner, name, mining
  pgn open              start the miner and the node, in the background
  pgn status            node, tickets, wallet and cards (--watch: follow it live)
  pgn cards             the graphics cards and what they do
  pgn start [card]      start mining, on every card or on one
  pgn stop [card]       stop after the current ticket: nothing is lost
  pgn address           the public address that mining pays to
  pgn log               the latest events (-n 50: the last 50)
  pgn update            is there a new version? (pgn update install: take it)
  pgn link              link this computer with another of yours (also: list, allow, remove, off, on)
  pgn backup [folder]   save a checked copy of the wallet
  pgn corpus            the extra corpus: every large gap, for research (pgn corpus on [folder], pgn corpus off)
  pgn quit              close the miner and the node properly
  pgn version

A card is its number in `pgn cards`, or a part of its name.
--json gives the answer of status, cards, log, corpus, update and link list to a script.
Exit codes: 0 done, 1 refused, 2 unknown command, 3 not running.
)";
#endif

bool terminal(FILE* file)
{
#ifdef Q_OS_WIN
    return _isatty(_fileno(file));
#else
    return isatty(fileno(file));
#endif
}
void print(FILE* file, const QString& text)
{
    const auto bytes = text.toUtf8();
    std::fwrite(bytes.constData(), 1, size_t(bytes.size()), file);
    std::fflush(file);
}
int fail(Exit code, const QString& reason)
{
    print(stderr, reason + '\n');
    return code;
}
QString dataRoot() { return app::resolvedMutableDataRoot(QCoreApplication::applicationDirPath(), QStringLiteral(PGN_GOLD_TESTNET_GENESIS), false); }

QString lockFile() { return dataRoot() + QStringLiteral("/.horizon-ui-" PGN_GOLD_TESTNET_GENESIS ".lock"); }

struct Reply {
    bool running{};
    QJsonObject value;
};
Reply ask(const QJsonObject& question, int patience)
{
    QLocalSocket socket;
    socket.connectToServer(app::horizonScopeName(dataRoot(), QStringLiteral(PGN_GOLD_TESTNET_GENESIS)));
    if (!socket.waitForConnected(1500)) return {};
    // Another user of this computer can take the name first: only the Horizon of this very user is believed.
#ifdef Q_OS_WIN
    const auto user = [](HANDLE process) {
        QByteArray told;
        HANDLE token{};
        if (process && OpenProcessToken(process, TOKEN_QUERY, &token)) {
            DWORD size{};
            GetTokenInformation(token, TokenUser, nullptr, 0, &size);
            QByteArray room(qsizetype(size), 0);
            if (size && GetTokenInformation(token, TokenUser, room.data(), size, &size)) {
                const auto sid = reinterpret_cast<const TOKEN_USER*>(room.constData())->User.Sid;
                told = QByteArray(static_cast<const char*>(sid), qsizetype(GetLengthSid(sid)));
            }
            CloseHandle(token);
        }
        return told;
    };
    ULONG owner{};
    if (!GetNamedPipeServerProcessId(HANDLE(socket.socketDescriptor()), &owner)) return {};
    const auto process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, owner);
    const auto theirs = user(process);
    if (process) CloseHandle(process);
    if (theirs.isEmpty() || theirs != user(GetCurrentProcess())) return {};
#else
    ucred peer{};
    socklen_t size = sizeof peer;
    if (getsockopt(int(socket.socketDescriptor()), SOL_SOCKET, SO_PEERCRED, &peer, &size) != 0 || peer.uid != getuid()) return {};
#endif
    socket.write(QJsonDocument(question).toJson(QJsonDocument::Compact) + '\n');
    QByteArray answer;
    QElapsedTimer age;
    age.start();
    while (!answer.contains('\n') && age.elapsed() < patience) {
        if (!socket.waitForReadyRead(int(patience - age.elapsed())) && socket.state() != QLocalSocket::ConnectedState) break;
        answer += socket.readAll();
    }
    return {true, QJsonDocument::fromJson(answer).object()};
}
bool alive(qint64 pid)
{
#ifdef Q_OS_WIN
    const auto process = OpenProcess(SYNCHRONIZE, FALSE, DWORD(pid));
    if (!process) return false;
    const bool runs = WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
    CloseHandle(process);
    return runs;
#else
    return pid > 0 && kill(pid_t(pid), 0) == 0;
#endif
}
const auto Closed = QStringLiteral("Horizon is not running. Open it with: " PGN_COMMAND " open");
// Horizon is there and said nothing: it is opening, or older than this command.
const auto Silent = QStringLiteral("Horizon did not answer: it is still opening, or older than this command.");

struct Look {
    int code{Done};
    QString reason;
    QJsonObject state;
};
Look look(bool fresh)
{
    const auto reply = ask({{"op", "status"}, {"fresh", fresh}}, 15000);
    if (!reply.running) return {NotRunning, Closed, {}};
    if (reply.value.contains("reason")) return {Refused, reply.value.value("reason").toString(), {}};
    if (reply.value.isEmpty()) return {Refused, Silent, {}};
    return {Done, {}, cli::state(reply.value)};
}
QString json(const QJsonValue& value)
{
    const auto document = value.isArray() ? QJsonDocument(value.toArray()) : QJsonDocument(value.toObject());
    return QString::fromUtf8(document.toJson(QJsonDocument::Compact)) + '\n';
}

int status(bool watch, bool script, const cli::Style& style)
{
    // Everything is read again once in a while; in between, what Horizon already knows.
    for (int turn = 0;; ++turn) {
        const auto seen = look(turn % 15 == 0);
        if (seen.code && (!watch || turn == 0)) return fail(Exit(seen.code), seen.reason);
        // Whoever reads the lines is told that Horizon is gone, and once it reads no more, this ends.
        if (seen.code && script) print(stdout, json(QJsonObject{{"running", seen.code != NotRunning}, {"reason", seen.reason}}));
        if (script && std::ferror(stdout)) return Refused;
        const auto text = seen.code ? seen.reason + '\n' : script ? json(seen.state) : cli::statusText(seen.state, style);
        if (watch && !script && terminal(stdout)) print(stdout, QStringLiteral("\x1b[H\x1b[2J") + text + '\n' + style.quiet(QStringLiteral("Ctrl+C to leave. Mining goes on.")) + '\n');
        else if (!seen.code) print(stdout, text);
        if (!watch) return Done;
        QThread::msleep(2000);
    }
}
int cards(bool script, const cli::Style& style)
{
    const auto seen = look(false);
    if (seen.code) return fail(Exit(seen.code), seen.reason);
    print(stdout, script ? json(seen.state.value("cards")) : cli::cardLines(seen.state, style).join('\n') + '\n');
    return Done;
}
int order(bool start, const QString& wanted)
{
    const auto seen = look(false);
    if (seen.code) return fail(Exit(seen.code), seen.reason);
    const auto choice = cli::choose(seen.state.value("cards").toArray(), wanted);
    if (!choice.error.isEmpty()) return fail(Usage, choice.error);
    int code = Done;
    for (const auto& item : choice.cards) {
        const auto card = item.toObject();
        const auto reply = ask({{"op", start ? "start" : "stop"}, {"card", card.value("id")}}, 15000);
        bool done = reply.value.value("done").toBool();
        auto said = !reply.running ? Closed : reply.value.isEmpty() ? QStringLiteral("No answer yet. See: " PGN_COMMAND " cards") : reply.value.value("reason").toString();
        // Without work from the network yet, the card is on but answers only with its first ticket.
        if (reply.running && reply.value.isEmpty() && start)
            for (const auto& now : look(false).state.value("cards").toArray())
                if (now.toObject().value("id") == card.value("id") && now.toObject().value("waiting").toBool()) {
                    done = true;
                    said = QStringLiteral("On. It mines as soon as the network gives it work.");
                }
        print(done ? stdout : stderr, card.value("name").toString() + QStringLiteral(": ") + (said.isEmpty() ? QStringLiteral("Mining.") : said) + '\n');
        if (!done) code = Refused;
    }
    return code;
}
int log(int count, bool script, const cli::Style& style)
{
    const QDir folder(dataRoot() + QStringLiteral("/diagnostics/flight"));
    QJsonArray events;
    const auto files = folder.entryInfoList({QStringLiteral("flight-*.jsonl")}, QDir::Files, QDir::Name);
    for (const auto& info : files.last(std::min<qsizetype>(files.size(), 3))) {
        QFile file(info.absoluteFilePath());
        if (!file.open(QIODevice::ReadOnly)) continue;
        while (!file.atEnd())
            if (const auto event = QJsonDocument::fromJson(file.readLine()).object(); !event.isEmpty()) events.append(event);
    }
    if (events.isEmpty()) return fail(Refused, QStringLiteral("Horizon has written no event on this computer yet."));
    const auto lines = diagnostics::timeline(events, count);
    for (auto line = lines.crbegin(); line != lines.crend(); ++line) {
        const auto when = QDateTime::fromMSecsSinceEpoch(line->atMs);
        const bool calm = line->tone == diagnostics::TimelineTone::Normal;
        if (script) print(stdout, json(QJsonObject{{"time", when.toUTC().toString(Qt::ISODateWithMs)}, {"kind", line->kind}, {"text", line->sentence}, {"ok", calm}}));
        else print(stdout, style.quiet(when.toString(QStringLiteral("d MMM HH:mm:ss"))) + QStringLiteral("  ") + (calm ? line->sentence : style.bad(line->sentence)) + '\n');
    }
    return Done;
}
// The key of the Mining wallet, made when mining starts for the first time (light_wallet_worker.py).
QString miningKey()
{
#ifdef Q_OS_WIN
    return dataRoot() + QStringLiteral("/light-worker/work-key.dpapi");
#else
    return dataRoot() + QStringLiteral("/light-worker/work-key.secret-ref");
#endif
}
#ifndef Q_OS_WIN
// Longer than the name of an entry of the keyring, the file holds the key itself (linux_light_key_vault.h).
bool keyInFile() { return QFileInfo(miningKey()).size() > 64; }
#endif
cli::Talk conversation()
{
    return {[](const QString& text) { print(stdout, text); }, []() -> std::optional<QString> {
#ifdef Q_OS_WIN
        if (_isatty(_fileno(stdin))) {
            if (_setmode(_fileno(stdin), _O_U16TEXT) == -1) return {};
            QString line;
            for (std::wint_t c; (c = std::fgetwc(stdin)) != WEOF;) {
                if (c == L'\n') return line;
                if (line.size() < 1000) line += QChar(char16_t(c));
            }
            return {};
        }
#endif
        QByteArray line;
        for (int c; (c = std::fgetc(stdin)) != EOF;) { if (c == '\n') return QString::fromUtf8(line); if (line.size() < 1000) line += char(c); }
        return {};
    }};
}
int setup()
{
    if (!terminal(stdin)) return fail(Usage, QStringLiteral(PGN_COMMAND " setup asks questions: run it in a terminal."));
    const auto data = dataRoot();
    // Two Horizons never write the same settings; the lock also stops one from opening meanwhile.
    const app::HorizonUiLease lease(lockFile());
    if (!lease.error().isEmpty()) return fail(Refused, lease.error());
    if (!lease.owned()) return fail(Refused, QStringLiteral("Horizon is running. Close it first with: " PGN_COMMAND " quit"));
    if (const auto error = app::installHorizonSettings(); !error.isEmpty()) return fail(Refused, error);
    QSettings settings;
    const auto role = app::horizonRoleFile(data);
    const auto usual = [] { auto one = app::firstRunDefaults(); one.autoMine = true; return one; }();
    const bool used = app::firstRunDone(settings) || QFileInfo::exists(role);
    const auto current = used ? app::currentFirstRunAnswers(settings, app::readStartupRole(true, true, role).role,
        !update::interruptedMiningRequest(data, QStringLiteral(PGN_GOLD_TESTNET_GENESIS)).isEmpty()) : usual;
    const auto answers = cli::askSetup(conversation(), current, used);
    if (!answers) return fail(Refused, QStringLiteral("\nNothing was changed."));
    app::FirstRunHooks hooks;
    hooks.forgetMining = [&data] { try { update::clearMiningRequested(data); } catch (const std::exception& error) { print(stderr, QString::fromUtf8(error.what()) + '\n'); } };
    const auto applied = app::applyFirstRun(*answers, settings, role, QStringLiteral("completed"), hooks, used ? &current : nullptr);
    for (const auto& warning : applied.warnings) print(stderr, warning + '\n');
    if (!applied.roleSaved) return fail(Refused, QStringLiteral("The startup mode could not be saved."));
    if (app::followCommandLink(QCoreApplication::applicationDirPath(), true)) print(stdout, QStringLiteral("\nThe command is now %1\n").arg(QDir::toNativeSeparators(app::commandLink())));
#ifndef Q_OS_WIN
    // The program that will make the key says whether a keyring can hold it.
    if (!QFileInfo::exists(miningKey())
        && QProcess::execute(QCoreApplication::applicationDirPath() + QStringLiteral("/EngineRuntime/light/pgn-light-key-provider"), {QStringLiteral("--keyring")}) == 3)
        print(stdout, QStringLiteral("\nNo open keyring here: without a window, Horizon keeps the key of your Mining wallet in a file\n"
                                     "that only this account can read. Keep this account to yourself.\n%1\n").arg(miningKey()));
#endif
    print(stdout, QStringLiteral("\nSaved. To start: " PGN_COMMAND " open\n"));
    return Done;
}
int open()
{
    if (const auto now = ask({{"op", "status"}, {"fresh", false}}, 1500); now.running) {
        print(stdout, now.value.value("reason").toString(QStringLiteral("Horizon is already running.")) + '\n');
        return Done;
    }
#ifdef Q_OS_WIN
    const auto program = QCoreApplication::applicationDirPath() + QStringLiteral("/PGN-Horizon.exe");
#else
    const auto program = QCoreApplication::applicationDirPath() + QStringLiteral("/PGN-Horizon");
#endif
    if (!QFileInfo(program).isExecutable()) return fail(Refused, QStringLiteral("PGN-Horizon is not beside this command."));
    QProcess horizon;
    horizon.setProgram(program);
    if (const auto error = cli::headlessSetupError(app::horizonRoleFile(dataRoot())); !error.isEmpty()) return fail(Refused, error);
    horizon.setArguments({QStringLiteral("--start-hidden")});
#ifdef Q_OS_WIN
    horizon.setStandardInputFile(QProcess::nullDevice());
    horizon.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* args) {
        args->flags &= ~CREATE_NEW_CONSOLE;
        args->flags |= DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP;
    });
#endif
    horizon.setStandardOutputFile(QProcess::nullDevice());
    horizon.setStandardErrorFile(QProcess::nullDevice());
    if (!horizon.startDetached()) return fail(Refused, QStringLiteral("Horizon could not be started: ") + horizon.errorString());
    print(stdout, QStringLiteral("Horizon is opening...\n"));
    for (QElapsedTimer age = [] { QElapsedTimer one; one.start(); return one; }(); age.elapsed() < 180000; QThread::msleep(1000))
        if (const auto seen = look(false); seen.code == Done) {
            print(stdout, QStringLiteral("Horizon is ready.\n"));
            return Done;
        }
    return fail(Refused, QStringLiteral("Horizon is not ready after 3 minutes. See: " PGN_COMMAND " log"));
}
#ifdef PGN_HEADLESS_COMMAND
#ifdef Q_OS_WIN
int windowsService(bool install)
{
    const auto program = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("PGN-Horizon.exe"));
    if (install) {
        if (const auto error = cli::headlessSetupError(app::horizonRoleFile(dataRoot())); !error.isEmpty()) return fail(Refused, error);
        if (!QFileInfo(program).isExecutable()) return fail(Refused, QStringLiteral("PGN-Horizon is not beside this command."));
    }
    using Operation = cli::WindowsRunOperation;
    using Result = cli::WindowsRunResult;
    const auto result = cli::updateWindowsRun(cli::windowsRunSettings(), install ? Operation::Install : Operation::Remove, program);
    if (result == Result::Foreign) return fail(Refused, QStringLiteral("The Windows sign-in entry named PGN Horizon belongs to another command."));
    if (result == Result::TooLong) return fail(Refused, QStringLiteral("The Windows sign-in command exceeds the 260-character Run limit. Install Horizon in a shorter path."));
    if (result == Result::InvalidCommand) return fail(Refused, QStringLiteral("The Windows sign-in command has an invalid PGN-Horizon.exe path."));
    if (result == Result::RegistryError) return fail(Refused, QStringLiteral("The Windows sign-in entry could not be changed for this account."));
    if (!install) return print(stdout, QStringLiteral("Horizon no longer opens at sign-in.\n")), Done;
    if (cli::windowsRunDisabled(cli::windowsStartupApprovedSettings()))
        return print(stdout, QStringLiteral("Saved, but it is turned off in Task Manager, Startup apps. Turn it on there.\n")), Done;
    return print(stdout, QStringLiteral("Horizon will open without a window each time you sign in. To turn it off: " PGN_COMMAND " service remove\n")), Done;
}
#endif
int service(const QString& action)
{
    if (action != "install" && action != "remove") return fail(Usage, QStringLiteral("Use: " PGN_COMMAND " service install, or " PGN_COMMAND " service remove"));
#ifdef Q_OS_WIN
    return windowsService(action == "install");
#else
    const auto file = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + QStringLiteral("/systemd/user/") + cli::serviceName();
    const auto systemd = [](const QStringList& words) {
        QProcess process;
        process.setProcessChannelMode(QProcess::ForwardedErrorChannel);
        process.start(QStringLiteral("systemctl"), QStringList{QStringLiteral("--user")} + words);
        return process.waitForFinished(20000) && process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
    };
    if (action == "remove") {
        if (!QFileInfo::exists(file)) return print(stdout, QStringLiteral("Horizon does not open with this session.\n")), Done;
        // Only the opening is forgotten: a Horizon that runs goes on.
        if (!systemd({QStringLiteral("disable"), cli::serviceName()}) || !QFile::remove(file) || !systemd({QStringLiteral("daemon-reload")}))
            return fail(Refused, QStringLiteral("The service could not be removed."));
        print(stdout, QStringLiteral("Horizon no longer opens with this session.\n"));
        return Done;
    }
    if (const auto error = cli::headlessSetupError(app::horizonRoleFile(dataRoot())); !error.isEmpty()) return fail(Refused, error);
    if (!app::followCommandLink(QCoreApplication::applicationDirPath(), true))
        return fail(Refused, QStringLiteral("%1 is another program: the service needs that name.").arg(app::commandLink()));
    const auto unit = cli::serviceUnit(app::commandLink()).toUtf8();
    QSaveFile output(file);
    if (!QDir().mkpath(QFileInfo(file).absolutePath()) || !output.open(QIODevice::WriteOnly) || output.write(unit) != unit.size() || !output.commit())
        return fail(Refused, QStringLiteral("The service could not be written: ") + output.errorString());
    if (!systemd({QStringLiteral("daemon-reload")}) || !systemd({QStringLiteral("enable"), cli::serviceName()}))
        return fail(Refused, QStringLiteral("systemd refused the service."));
    print(stdout, QStringLiteral("Horizon will open with this session, without a window.\n"
                                 "To open it when the computer starts, before anyone signs in, run once: loginctl enable-linger\n"));
    return Done;
#endif
}
#endif
int updates(const QString& action, bool script)
{
    if (!action.isEmpty() && action != "install") return fail(Usage, QStringLiteral("Use: " PGN_COMMAND " update, or " PGN_COMMAND " update install"));
    QElapsedTimer age;
    age.start();
    const auto told = [](bool install) { return ask({{"op", "update"}, {"install", install}}, 15000); };
    auto now = told(false);
    for (; now.value.value("state") == "checking" && age.elapsed() < 60000; now = told(false)) QThread::msleep(500);
    if (!now.running) return fail(NotRunning, Closed);
    if (now.value.isEmpty()) return fail(Refused, Silent);
    if (now.value.contains("reason")) return fail(Refused, now.value.value("reason").toString());
    const auto words = [](const QJsonObject& value) {
        auto text = value.value("label").toString().remove(QStringLiteral("Updates · "));
        if (!text.isEmpty()) text[0] = text.at(0).toUpper();
        return text;
    };
    const auto state = now.value.value("state").toString();
    if (state != "update" || action.isEmpty()) {
        const bool good = state == "update" || state == "current";
        if (script) return print(stdout, json(QJsonObject{{"state", state}, {"text", words(now.value)}, {"detail", now.value.value("detail")}})), good ? Done : Refused;
        print(good ? stdout : stderr, QStringLiteral("Updates: ") + words(now.value) + '\n');
        if (!good && now.value.contains("detail")) print(stderr, now.value.value("detail").toString() + '\n');
        else if (state == "update") print(stdout, QStringLiteral("Install: " PGN_COMMAND " update install. Mining pauses while Horizon restarts.\n"));
        return good ? Done : Refused;
    }
    const auto started = told(true);
    if (!started.value.value("done").toBool()) return fail(Refused, started.value.value("reason").toString(Silent));
    QString last;
    for (age.start(); age.elapsed() < 3600000; QThread::msleep(1000)) {
        now = told(false);
        if (!now.running) break; // it restarts
        if (now.value.isEmpty()) continue;
        if (!now.value.value("working").toBool()) return fail(Refused, now.value.value("detail").toString());
        // The figures of a download move on one line of a terminal, and stay out of a file.
        const auto text = words(now.value);
        const auto step = text.section(' ', 0, 0);
        if (terminal(stdout)) print(stdout, QStringLiteral("\r\x1b[K") + text);
        else if (!step.isEmpty() && step.at(0).isLetter() && step != last) print(stdout, text + '\n');
        last = step;
    }
    if (now.running) return fail(Refused, QStringLiteral("\nThe update is still running after an hour. See: " PGN_COMMAND " log"));
    print(stdout, QStringLiteral("\nHorizon restarts...\n"));
    for (age.start(); age.elapsed() < 300000; QThread::msleep(1000))
        if (const auto seen = look(false); seen.code == Done) {
            print(stdout, QStringLiteral("Horizon %1 is ready.\n").arg(seen.state.value("version").toString()));
            return Done;
        }
    return fail(Refused, QStringLiteral("Horizon is not back after 5 minutes. See: " PGN_COMMAND " log"));
}
int backup(const QString& place)
{
    const auto target = QFileInfo(place.isEmpty() ? QDir::homePath() : place).absoluteFilePath();
    if (!QFileInfo(target).isDir() && !QFileInfo(QFileInfo(target).absolutePath()).isDir()) return fail(Usage, QStringLiteral("There is no such folder: ") + target);
    const auto reply = ask({{"op", "backup"}, {"place", target}}, 600000);
    if (!reply.running) return fail(NotRunning, Closed);
    const auto& told = reply.value;
    if (!told.value("done").toBool()) return fail(Refused, told.value("reason").toString(Silent));
    print(stdout, QStringLiteral("Saved and checked: %1\n").arg(told.value("file").toString()));
    const auto say = [](const char* text) { print(stdout, QString::fromUtf8(text) + '\n'); };
    if (told.value("keys").toBool())
        say(told.value("encrypted").toBool() ? "This wallet is encrypted: the file asks for the passphrase it has today."
                                             : "This wallet isn't encrypted: anyone who gets this file can spend its coins.");
    if (told.value("same_drive").toBool()) say("It is on the same drive as the wallet: copy it to another drive or computer.");
    if (told.value("mining_wallet").toBool()) say("Your Mining wallet is not in this file: mining rewards can't be restored from it.");
#ifndef Q_OS_WIN
    if (keyInFile()) print(stdout, QStringLiteral("The key of the Mining wallet is this file. Copy it too, and keep the copy private:\n%1\n").arg(miningKey()));
#endif
    return Done;
}
int corpus(const QString& action, const QString& place, bool script, const cli::Style& style)
{
    if ((!action.isEmpty() && action != "on" && action != "off") || (!place.isEmpty() && action != "on"))
        return fail(Usage, QStringLiteral("Use: " PGN_COMMAND " corpus, " PGN_COMMAND " corpus on, " PGN_COMMAND " corpus on FOLDER, " PGN_COMMAND " corpus off"));
    QJsonObject wish{{"op", action}};
    if (!place.isEmpty()) {
        const QFileInfo folder(place);
        if (!folder.isDir()) return fail(Usage, QStringLiteral("There is no such folder: ") + folder.absoluteFilePath());
        if (!folder.isWritable()) return fail(Refused, QStringLiteral("Your account cannot write in this folder: ") + folder.absoluteFilePath());
        wish.insert("folder", folder.absoluteFilePath());
    }
    auto told = ask({{"op", "corpus"}, {"wish", wish}}, 60000);
    if (!told.running) return fail(NotRunning, Closed);
    if (!told.value.value("done").toBool()) return fail(Refused, told.value.value("reason").toString(Silent));
    const auto left = told.value.value("left");
    // It is on once its program runs, a few seconds later.
    for (int looks = 0; action == "on" && looks < 10 && told.value.value("state") == "starting" && !told.value.contains("held"); ++looks) {
        QThread::msleep(1000);
        auto now = ask({{"op", "corpus"}}, 60000);
        if (!now.value.value("done").toBool()) break;
        told = now;
    }
    if (!left.isUndefined()) told.value.insert("left", left);
    told.value.remove("done");
    return print(stdout, script ? json(told.value) : cli::corpusText(told.value, style)), Done;
}
int link(const QString& action, const QString& name, bool script)
{
    static const QStringList known{"", "list", "allow", "remove", "off", "on"};
    const bool named = action == "allow" || action == "remove";
    if (!known.contains(action) || named == name.isEmpty())
        return fail(Usage, QStringLiteral("Use: " PGN_COMMAND " link, " PGN_COMMAND " link list, " PGN_COMMAND " link allow NAME, " PGN_COMMAND " link remove NAME, " PGN_COMMAND " link off, " PGN_COMMAND " link on"));
    const auto wish = [](const QJsonObject& one) { return ask({{"op", "link"}, {"wish", one}}, 10000); };
    const auto told = wish(action == "off" || action == "on" ? QJsonObject{{"op", action}} : QJsonObject{});
    if (!told.running) return fail(NotRunning, Closed);
    if (!told.value.value("done").toBool()) return fail(Refused, told.value.value("reason").toString(Silent));
    if (action == "off") return print(stdout, QStringLiteral("Remote access is off: no other computer sees or commands a card here.\n")), Done;
    if (action == "on") return print(stdout, QStringLiteral("Remote access is allowed again, with the rights given before.\n")), Done;
    if (action == "list") return print(stdout, script ? json(QJsonObject{{"computers", told.value.value("computers")}, {"off", told.value.value("off").toBool()}, {"window", told.value.value("window").toBool()}}) : cli::computersText(told.value)), Done;
    if (!terminal(stdin)) return fail(Usage, QStringLiteral(PGN_COMMAND " link asks questions: run it in a terminal."));
    if (action != "remove" && told.value.value("window").toBool())
        return fail(Refused, QStringLiteral("Horizon has a window on this computer. Use PROFILE, Your computers there."));
    const auto talk = conversation();
    if (named) {
        const auto one = cli::computerNamed(told.value, name);
        const auto called = one.value("name").toString();
        if (one.isEmpty()) return fail(Usage, QStringLiteral("No linked computer is called \"%1\". See: " PGN_COMMAND " link list").arg(name));
        QJsonObject change{{"op", action}, {"device", one.value("id")}};
        if (action == "allow") {
            const auto cards = cli::askRights(talk, called, one.value("allowed").toArray());
            if (!cards) return fail(Refused, QStringLiteral("\nNothing was changed."));
            change.insert("cards", *cards);
        } else if (const auto sure = cli::yes(talk, QStringLiteral("Unlink %1? Both computers forget each other.").arg(called), false); !sure || !*sure)
            return fail(Refused, QStringLiteral("Nothing was changed."));
        const auto answer = wish(change);
        if (!answer.value.value("done").toBool()) return fail(Refused, answer.value.value("reason").toString(answer.running ? Silent : Closed));
        print(stdout, action == "allow" ? QStringLiteral("Saved.\n") : QStringLiteral("%1 is unlinked.\n").arg(called));
        return Done;
    }
    if (told.value.value("off").toBool()) return fail(Refused, QStringLiteral("Remote access is off on this computer. Allow it again: " PGN_COMMAND " link on"));
    return cli::linkComputer(talk, [&](const QJsonObject& one) { return wish(one).value; }, [] { QThread::msleep(500); }) ? Done : Refused;
}
int address()
{
    auto seen = look(false);
    if (!seen.code && !seen.state.contains("mining_address") && !QFileInfo::exists(miningKey()))
        return fail(Refused, QStringLiteral("No mining address yet: it is made when this computer mines for the first time. See: " PGN_COMMAND " start"));
    // A Horizon that has just opened learns it a few seconds later.
    for (int looks = 0; !seen.code && looks < 20 && !seen.state.contains("mining_address"); ++looks) {
        QThread::msleep(1000);
        seen = look(false);
    }
    if (seen.code) return fail(Exit(seen.code), seen.reason);
    const auto address = seen.state.value("mining_address").toString();
    if (address.isEmpty()) return fail(Refused, QStringLiteral("The mining address is not known yet. Try again in a moment."));
    print(stdout, address + '\n');
    return Done;
}
int quit()
{
    const auto reply = ask({{"op", "quit"}}, 5000);
    if (!reply.running) return fail(NotRunning, QStringLiteral("Horizon is not running."));
    if (!reply.value.value("done").toBool()) return fail(Refused, reply.value.value("reason").toString(Silent));
    print(stdout, QStringLiteral("Horizon is closing: the cards, then the node...\n"));
    const auto pid = reply.value.value("pid").toInteger();
    for (QElapsedTimer age = [] { QElapsedTimer one; one.start(); return one; }(); age.elapsed() < 180000; QThread::msleep(500))
        if (!alive(pid)) {
            print(stdout, QStringLiteral("Horizon is closed.\n"));
            return Done;
        }
    return fail(Refused, QStringLiteral("Horizon is still closing after 3 minutes."));
}
#ifndef PGN_HEADLESS_COMMAND
// The live screen: it runs these same commands, and gives the terminal back to those that ask questions.
int dashboard()
{
    cli::Dashboard screen([](const QStringList& words) {
        const auto verb = words.value(0);
        const int code = verb == "setup" ? setup() : verb == "link" ? link(words.value(1), words.value(2), false) : address();
        print(stdout, QStringLiteral("\nPress Enter to go back to the screen."));
        conversation().hear();
        return code;
    });
    if (!screen.open()) return print(stdout, QString::fromUtf8(Help)), Done;
    const int code = QCoreApplication::exec();
    screen.close();
    print(stdout, screen.running() ? QStringLiteral("This screen is closed. Horizon goes on as it was.\n") : QStringLiteral("This screen is closed.\n"));
    return code;
}
#endif
}

int main(int argc, char** argv)
{
    QCoreApplication application(argc, argv);
    QCoreApplication::setOrganizationName("PGN");
    QCoreApplication::setApplicationName("PGN Horizon");
    bool colours = terminal(stdout) && qEnvironmentVariableIsEmpty("NO_COLOR") && qgetenv("TERM") != "dumb";
#ifdef Q_OS_WIN
    SetConsoleOutputCP(CP_UTF8);
    DWORD mode{};
    const auto screen = GetStdHandle(STD_OUTPUT_HANDLE);
    if (colours) colours = GetConsoleMode(screen, &mode) && SetConsoleMode(screen, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
#endif
    auto words = QCoreApplication::arguments().mid(1);
    const auto take = [&words](const QString& option) { return words.removeAll(option) > 0; };
    const bool help = take("--help") | take("-h"), script = take("--json");
#ifdef PGN_HEADLESS_COMMAND
    constexpr bool watch = false;
#else
    const bool watch = take("--watch");
#endif
    const cli::Style style{colours && !script};
    int count = 30;
    if (const auto at = words.indexOf("-n"); at >= 0) {
        bool ok = at + 1 < words.size();
        if (ok) count = words.at(at + 1).toInt(&ok);
        if (!ok || count < 1 || count > 5000) return fail(Usage, QStringLiteral("-n wants a number of lines, for example: " PGN_COMMAND " log -n 50"));
        words.remove(at, 2);
    }
    const auto verb = words.isEmpty() ? QString{} : words.takeFirst();
#ifndef Q_OS_WIN
    if (!watch) std::signal(SIGPIPE, SIG_IGN); // an order goes on to its last card, even once nobody reads its answers
#endif
#ifndef PGN_HEADLESS_COMMAND
    if (verb.isEmpty() && !help && !script && colours && terminal(stdin)) return dashboard();
#endif
    if (help || verb.isEmpty() || verb == "help") return print(stdout, QString::fromUtf8(Help)), Done;
    const auto extra = words.value(0);
    if (extra.startsWith('-') || words.size() > (verb == "link" || verb == "corpus" ? 2 : 1) || (!extra.isEmpty() && verb != "start" && verb != "stop" && verb != "service" && verb != "update" && verb != "backup" && verb != "link" && verb != "corpus"))
        return fail(Usage, QStringLiteral("Not understood: %1. See: " PGN_COMMAND " help").arg(extra.startsWith('-') || words.size() < 2 ? extra : words.last()));
    if (verb == "status") return status(watch, script, style);
    if (verb == "cards") return cards(script, style);
    if (verb == "start" || verb == "stop") return order(verb == "start", extra);
    if (verb == "log") return log(count, script, style);
    if (verb == "setup") return setup();
    if (verb == "open") return open();
    if (verb == "quit") return quit();
#ifdef PGN_HEADLESS_COMMAND
    if (verb == "service") return service(extra);
#endif
    if (verb == "update") return updates(extra, script);
    if (verb == "backup") return backup(extra);
    if (verb == "link") return link(extra, words.value(1), script);
    if (verb == "corpus") return corpus(extra, words.value(1), script, style);
    if (verb == "address") return address();
    if (verb == "version" || verb == "--version") {
        // The version of this package, Horizon open or not; a program built by hand asks the one that runs.
        QFile package(QCoreApplication::applicationDirPath() + QStringLiteral("/components.json"));
        if (package.open(QIODevice::ReadOnly))
            if (const auto release = QJsonDocument::fromJson(package.readAll()).object().value("release_version").toString(); !release.isEmpty())
                return print(stdout, release + '\n'), Done;
        const auto seen = look(false);
        if (seen.code) return fail(Exit(seen.code), seen.reason);
        const auto release = seen.state.value("version").toString();
        if (release.isEmpty()) return fail(Refused, QStringLiteral("This copy of Horizon does not say its version."));
        print(stdout, release + '\n');
        return Done;
    }
    return fail(Usage, QStringLiteral("Unknown command: %1. See: " PGN_COMMAND " help").arg(verb));
}
