#pragma once
// Horizon opens again by itself after Windows Update restarted the computer (24 Dec 2026: three days with nobody in
// front of the miners). Windows does it for the programs that asked (RegisterApplicationRestart) and were open for a
// minute; it signs the last user in again and locks the screen, unless that was switched off. The mining that ran goes
// on through its marker (mining_requested_marker.h). A crash is not concerned: Windows would ask a question on screen.
#include <QString>
#include <QStringList>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace pgn::app {
inline constexpr qsizetype WindowsRestartLimit{1024}; // RESTART_MAX_CMD_LINE

// The options of this launch, program name left out, as Windows gives them back: minimized, nobody is there to look.
// Empty: do not ask, a test or a developer opened this one.
inline QString windowsRestartOptions(QStringList arguments)
{
    if (!arguments.isEmpty()) arguments.removeFirst();
    if (arguments.contains(QStringLiteral("--start-hidden")) ||
        (!arguments.isEmpty() && !arguments.first().startsWith(QStringLiteral("--")))) return {};
    for (const auto* once : {"--update-healthcheck", "--resume-mining", "--start-minimized"})
        arguments.removeAll(QString::fromLatin1(once));
    for (const auto& argument : arguments)
        if (argument.contains(QLatin1Char('"')) || argument.endsWith(QLatin1Char('\\'))) return {};
    for (auto& argument : arguments)
        if (argument.contains(QLatin1Char(' '))) argument = QLatin1Char('"') + argument + QLatin1Char('"');
    arguments.append(QStringLiteral("--start-minimized"));
    const auto options = arguments.join(QLatin1Char(' '));
    return options.size() < WindowsRestartLimit ? options : QString{};
}

// Asked again at every launch: an update moves the program to another folder. False: Windows was not asked.
inline bool openAgainAfterWindowsRestart(const QStringList& arguments)
{
    const auto options = windowsRestartOptions(arguments);
    if (options.isEmpty()) return false;
#ifdef _WIN32
    return SUCCEEDED(RegisterApplicationRestart(reinterpret_cast<PCWSTR>(options.utf16()),
                                                RESTART_NO_CRASH | RESTART_NO_HANG));
#else
    return false;
#endif
}

// Windows closes everything now (restart, shutdown, sign-out): the user stopped nothing, so the mining they asked for is
// kept for the next opening, as after a power cut.
inline bool windowsSessionEnding()
{
#ifdef _WIN32
    return GetSystemMetrics(SM_SHUTTINGDOWN) != 0;
#else
    return false;
#endif
}
} // namespace pgn::app
