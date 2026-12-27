#pragma once

#include <QDir>
#include <QString>

// `pgn service`: Horizon without a window, opened with the session of this user by systemd (Ubuntu).
namespace pgn::cli {

inline QString serviceName() { return QStringLiteral("pgn-horizon.service"); }

// A path in a unit file: quoted, and % is systemd's own sign.
inline QString unitPath(QString path)
{
    return u'"' + path.replace('\\', QStringLiteral("\\\\")).replace('"', QStringLiteral("\\\"")).replace('%', QStringLiteral("%%")) + u'"';
}

// Horizon replaces its own process when it updates or changes mode: systemd follows the group, not the first process.
// Stopping asks for a proper close, so the ticket and the node are kept; only a Horizon that never closes is ended.
inline QString serviceUnit(const QString& program)
{
    const auto pgn = unitPath(program);
    return QStringLiteral("[Unit]\n"
                          "Description=PGN Horizon, without a window\n\n"
                          "[Service]\n"
                          "Type=oneshot\n"
                          "RemainAfterExit=yes\n"
                          "ExecStart=%1 open --no-window\n"
                          "ExecStop=%1 quit\n"
                          "TimeoutStartSec=300\n"
                          "TimeoutStopSec=240\n\n"
                          "[Install]\n"
                          "WantedBy=default.target\n").arg(pgn);
}

}
