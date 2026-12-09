#pragma once

// Task 81 (all nodes equal), 9 Dec 2026: a Full Node helps others join only if they can reach its
// P2P port. Windows Firewall allows a program by its path, and every Horizon update installs PGN Core
// in a new cohort folder: each update asked again, and a missed or refused prompt closed the node to
// the network for good (ALEX had over 40 such rules, one of them "Block"). One inbound rule for the
// P2P port stays valid across updates. It is added only when the user presses the Diagnostics button,
// through Windows' own elevation prompt (UAC): nothing is changed silently (task 82).

#include <QString>
#include <QStringList>

#ifdef Q_OS_WIN
#include <windows.h>
#include <shellapi.h>
#endif

namespace pgn::app {

inline QString peerPortFirewallRuleName(int port)
{
    return QStringLiteral("PGN Horizon peers (TCP %1)").arg(port);
}

// The command run elevated: the rule of the same name is replaced, never duplicated.
inline QString peerPortFirewallCommand(int port)
{
    const auto name = peerPortFirewallRuleName(port);
    return QStringLiteral("/c netsh advfirewall firewall delete rule name=\"%1\" >nul 2>&1 & "
                          "netsh advfirewall firewall add rule name=\"%1\" dir=in action=allow protocol=TCP localport=%2 profile=any")
        .arg(name).arg(port);
}

// Asks Windows to run the command elevated; false when the user declines at once or nothing could start.
inline bool requestPeerPortFirewallRule(int port)
{
#ifdef Q_OS_WIN
    if (port <= 0 || port > 65535) return false;
    const auto parameters = peerPortFirewallCommand(port).toStdWString();
    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NO_CONSOLE;
    info.lpVerb = L"runas";
    info.lpFile = L"cmd.exe";
    info.lpParameters = parameters.c_str();
    info.nShow = SW_HIDE;
    // The interface never waits for it: NET-04 shows the incoming connections once peers arrive.
    if (!ShellExecuteExW(&info)) return false;
    if (info.hProcess) CloseHandle(info.hProcess);
    return true;
#else
    Q_UNUSED(port);
    return false;
#endif
}

} // namespace pgn::app
