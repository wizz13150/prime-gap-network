#pragma once

#include "app/horizon_home.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QStandardPaths>
#include <QString>
#include <algorithm>
#include <cstdio>
#ifdef Q_OS_WIN
#include "cli/service.h"
#endif

// `pgn` at one place that never moves, while each update lives in its own folder: ~/.local/bin/pgn on Ubuntu,
// %LOCALAPPDATA%\PGN\pgn.cmd on Windows. It leads to the command of the version in use. Horizon turns it to itself when it
// opens and when an update is kept, so a terminal can find the current version.
namespace pgn::app {

#ifdef Q_OS_WIN
inline QString commandLink(const QString& home = horizonHome()) { return home + QStringLiteral("/pgn.cmd"); }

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
inline QString commandLink(const QString& home = QDir::homePath()) { return home + QStringLiteral("/.local/bin/pgn"); }
#endif

// True when the link leads to the `pgn` of this folder. Another program of that name is never replaced.
inline bool followCommandLink(const QString& applicationDirectory, bool create, const QString& path = commandLink())
{
#ifdef Q_OS_WIN
    const auto program = applicationDirectory + QStringLiteral("/pgn.exe");
    if (path == commandLink({}) || !QFileInfo::exists(program) || (!create && !QFileInfo::exists(path))) return false;
    const auto wanted = commandScript(program, path);
    if (QFile file(path); file.open(QIODevice::ReadOnly) && file.readAll() == wanted) return true;
    QSaveFile fresh(path);
    return fresh.open(QIODevice::WriteOnly) && fresh.write(wanted) == wanted.size() && fresh.commit();
#else
    const auto program = applicationDirectory + QStringLiteral("/pgn");
    const QFileInfo link(path);
    if (link.isSymLink()) {
        const QFileInfo target(link.symLinkTarget());
        if (target.absoluteFilePath() == program) return true;
        if (target.fileName() != "pgn" || (target.exists() && !QFileInfo::exists(target.absolutePath() + QStringLiteral("/PGN-Horizon")))) return false;
    } else if (link.exists() || !create) return false;
    if (!QFileInfo(program).isExecutable() || !QDir().mkpath(link.absolutePath())) return false;
    const auto fresh = path + QStringLiteral(".new");
    QFile::remove(fresh);
    return QFile::link(program, fresh) && std::rename(QFile::encodeName(fresh).constData(), QFile::encodeName(path).constData()) == 0;
#endif
}

// What Horizon does by itself: an update brings the command to someone who never ran `pgn setup`.
inline void keepCommandLink(const QString& applicationDirectory)
{
    if (qEnvironmentVariableIsSet("PGN_HORIZON_HOME")) return; // a Horizon on trial beside the one of this person
#ifdef Q_OS_WIN
    followCommandLink(applicationDirectory, true);
    const auto program = QDir(applicationDirectory).filePath(QStringLiteral("PGN-Horizon.exe"));
    const auto refreshed = cli::updateWindowsRun(cli::windowsRunSettings(), cli::WindowsRunOperation::Refresh, program);
    if (refreshed == cli::WindowsRunResult::TooLong)
        std::fputs("The Windows sign-in command exceeds the 260-character Run limit.\n", stderr);
    if (refreshed == cli::WindowsRunResult::RegistryError)
        std::fputs("The Windows sign-in command could not be updated.\n", stderr);
#else
    // A `pgn` that already answers in a terminal and is not ours keeps its name.
    followCommandLink(applicationDirectory, QStandardPaths::findExecutable(QStringLiteral("pgn")).isEmpty());
#endif
}

}
