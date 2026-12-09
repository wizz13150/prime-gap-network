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

// The command run elevated: the rule of the same name is replaced, never duplicated. netsh is named by its
// full path in the Windows system folder: Horizon is portable and its folder is writable, so a bare name could
// run a planted netsh.exe with administrator rights (Fable review, 9 Dec).
inline QString peerPortFirewallCommand(int port, const QString& systemFolder)
{
    const auto name = peerPortFirewallRuleName(port);
    const auto netsh = QStringLiteral("\"%1\\netsh.exe\"").arg(systemFolder);
    // /s /c "<whole line>": cmd then strips exactly the first and last quote, the two added here. Without /s, a
    // line starting with a quote lost the quote of netsh's path and of the rule name, and nothing ran (Fable, 9 Dec).
    return QStringLiteral("/s /c \"%3 advfirewall firewall delete rule name=\"%1\" >nul 2>&1 & "
                          "%3 advfirewall firewall add rule name=\"%1\" dir=in action=allow protocol=TCP localport=%2 profile=any\"")
        .arg(name).arg(port).arg(netsh);
}

// Asks Windows to run the command elevated; false when the user declines at once or nothing could start.
inline bool requestPeerPortFirewallRule(int port)
{
#ifdef Q_OS_WIN
    if (port <= 0 || port > 65535) return false;
    wchar_t system[MAX_PATH]{};
    const auto length = GetSystemDirectoryW(system, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) return false;
    const auto folder = QString::fromWCharArray(system, int(length));
    const auto parameters = peerPortFirewallCommand(port, folder).toStdWString();
    const auto shell = (folder + QStringLiteral("\\cmd.exe")).toStdWString();
    const auto directory = folder.toStdWString();
    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NO_CONSOLE;
    info.lpVerb = L"runas";
    info.lpFile = shell.c_str();
    info.lpDirectory = directory.c_str();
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
