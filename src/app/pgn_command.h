#pragma once

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QString>
#include <cstdio>

// Ubuntu: `pgn` typed anywhere. ~/.local/bin/pgn leads to the command of the version in use; Horizon turns the link
// to itself when it opens after an update, so the link and the service that uses it never point to a removed version.
namespace pgn::app {

inline QString commandLink(const QString& home = QDir::homePath()) { return home + QStringLiteral("/.local/bin/pgn"); }

// True when the link leads to the `pgn` of this folder. Another program of that name is never replaced.
inline bool followCommandLink(const QString& applicationDirectory, bool create, const QString& path = commandLink())
{
#ifdef Q_OS_WIN
    Q_UNUSED(applicationDirectory) Q_UNUSED(create) Q_UNUSED(path)
    return false;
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

}
