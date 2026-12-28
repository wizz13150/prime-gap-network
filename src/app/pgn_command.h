#pragma once

#include "app/horizon_home.h"
#include "cli/command_name.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QString>
#include <algorithm>
#include <cstdio>
#ifdef Q_OS_WIN
#include "cli/service.h"
#endif

// `pgn` or `pgn-headless` at one place that never moves, while each update lives in its own folder: ~/.local/bin on Ubuntu,
// %LOCALAPPDATA%\PGN on Windows. It leads to the command of the version in use. Horizon turns it to itself when it
// opens and when an update is kept, so a terminal can find the current version.
namespace pgn::app {

#ifdef Q_OS_WIN
inline QString commandLink(const QString& home = horizonHome(), const QString& name = QStringLiteral(PGN_COMMAND)) { return home + u'/' + name + QStringLiteral(".cmd"); }

// Below its own folder the program is written from there: a user name with accents never enters the file.
inline QByteArray commandScript(const QString& program, const QString& path)
{
    const auto below = QDir(QFileInfo(path).absolutePath()).relativeFilePath(program);
    const bool inside = !below.startsWith("..") && !QDir::isAbsolutePath(below);
    auto target = QDir::toNativeSeparators(inside ? below : program);
    target.replace('%', "%%");
    const bool plain = std::ranges::all_of(target, [](QChar one) { return one.unicode() < 128; });
    return (QStringLiteral("@echo off\r\n") + (plain ? QString{} : QStringLiteral("chcp 65001 >nul\r\n")) + '"' + (inside ? QStringLiteral("%~dp0") : QString{})
            + target + QStringLiteral("\" %*\r\n")).toUtf8();
}
#else
inline QString commandLink(const QString& home = QDir::homePath(), const QString& name = QStringLiteral(PGN_COMMAND)) { return home + QStringLiteral("/.local/bin/") + name; }
#endif

// True when the link leads to the command of this folder. Another program of that name is never replaced.
inline bool followCommandLink(const QString& applicationDirectory, bool create, const QString& path = commandLink())
{
#ifdef Q_OS_WIN
    const auto program = applicationDirectory + u'/' + QFileInfo(path).completeBaseName() + QStringLiteral(".exe");
    if (path == commandLink({}, QFileInfo(path).completeBaseName()) || !QFileInfo::exists(program) || (!create && !QFileInfo::exists(path))) return false;
    const auto wanted = commandScript(program, path);
    if (QFile file(path); file.open(QIODevice::ReadOnly) && file.readAll() == wanted) return true;
    QSaveFile fresh(path);
    return fresh.open(QIODevice::WriteOnly) && fresh.write(wanted) == wanted.size() && fresh.commit();
#else
    const auto name = QFileInfo(path).fileName(), program = applicationDirectory + u'/' + name;
    const QFileInfo link(path);
    if (link.isSymLink()) {
        const QFileInfo target(link.symLinkTarget());
        if (target.absoluteFilePath() == program) return true;
        if (target.fileName() != name || (target.exists() && !QFileInfo::exists(target.absolutePath() + QStringLiteral("/PGN-Horizon")))) return false;
    } else if (link.exists() || !create) return false;
    if (!QFileInfo(program).isExecutable() || !QDir().mkpath(link.absolutePath())) return false;
    const auto fresh = path + QStringLiteral(".new");
    QFile::remove(fresh);
    return QFile::link(program, fresh) && std::rename(QFile::encodeName(fresh).constData(), QFile::encodeName(path).constData()) == 0;
#endif
}

#ifdef PGN_WITHOUT_WINDOW
// What Horizon does by itself: the command, whichever this package holds, follows each update.
inline void keepCommandLink(const QString& applicationDirectory)
{
    if (qEnvironmentVariableIsSet("PGN_HORIZON_HOME")) return; // a Horizon on trial beside the one of this person
#ifdef Q_OS_WIN
    for (const auto* name : {"pgn", "pgn-headless"}) followCommandLink(applicationDirectory, true, commandLink(horizonHome(), QString::fromLatin1(name)));
    const auto program = QDir(applicationDirectory).filePath(QStringLiteral("PGN-Horizon.exe"));
    const auto refreshed = cli::updateWindowsRun(cli::windowsRunSettings(), cli::WindowsRunOperation::Refresh, program);
    if (refreshed == cli::WindowsRunResult::TooLong)
        std::fputs("The Windows sign-in command exceeds the 260-character Run limit.\n", stderr);
    if (refreshed == cli::WindowsRunResult::RegistryError)
        std::fputs("The Windows sign-in command could not be updated.\n", stderr);
#else
    // A command that already answers in a terminal and is not ours keeps its name.
    for (const auto* text : {"pgn", "pgn-headless"}) {
        const auto name = QString::fromLatin1(text);
        followCommandLink(applicationDirectory, QStandardPaths::findExecutable(name).isEmpty(), commandLink(QDir::homePath(), name));
    }
#endif
}
#else
// Horizon with its window brings no command and no sign-in entry. The Beta 153 did: they go, and only those. PGN CLI and
// PGN headless live in folders whose package names its edition.
inline bool ofFormerPackage(const QString& program)
{
    const auto folder = QFileInfo(program).absolutePath();
    if (!QFileInfo::exists(folder)) return true;
    QFile deployment(folder + QStringLiteral("/UpdateRuntime/deployment.json"));
    if (!deployment.open(QIODevice::ReadOnly)) return false;
    const auto package = QJsonDocument::fromJson(deployment.read(8192)).object();
    return !package.isEmpty() && !package.contains("edition");
}

inline bool dropFormerCommand(const QString& path)
{
#ifdef Q_OS_WIN
    QFile script(path);
    if (!script.open(QIODevice::ReadOnly)) return false;
    static const QRegularExpression line(QStringLiteral("\\A@echo off\r\n(?:chcp 65001 >nul\r\n)?\"(%~dp0)?([^\"\r\n]+\\\\pgn\\.exe)\" %\\*\r\n\\z"));
    const auto told = line.match(QString::fromUtf8(script.read(4096)));
    if (!told.hasMatch()) return false;
    script.close();
    auto program = QDir::fromNativeSeparators(told.captured(2)).replace(QStringLiteral("%%"), QStringLiteral("%"));
    if (!told.captured(1).isEmpty()) program = QFileInfo(path).absolutePath() + u'/' + program;
#else
    if (!QFileInfo(path).isSymLink()) return false;
    const auto program = QFileInfo(path).symLinkTarget();
    if (QFileInfo(program).fileName() != "pgn") return false;
#endif
    return ofFormerPackage(program) && QFile::remove(path);
}

#ifdef Q_OS_WIN
inline bool dropFormerSignIn(cli::WindowsRunLocation run)
{
    const auto current = cli::windows_run_detail::read(run, false);
    const auto program = current ? cli::windows_run_detail::program(*current) : QString{};
    return !program.isEmpty() && ofFormerPackage(program) && cli::updateWindowsRun(run, cli::WindowsRunOperation::Remove, {}) == cli::WindowsRunResult::Written;
}
#endif
#endif

}
