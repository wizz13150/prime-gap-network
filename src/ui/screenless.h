#pragma once

#include <QGuiApplication>
#include <string_view>

namespace pgn::ui {
// Before QApplication. True when Horizon was asked to run without a window.
inline bool prepareScreenless(int argc, char** argv)
{
    // The older way to ask, two variables, is the same request.
    bool requested = qEnvironmentVariableIsSet("PGN_HORIZON_HEADLESS") ||
        (qEnvironmentVariableIsSet("PGN_HORIZON_NO_FIRST_RUN") && qgetenv("QT_QPA_PLATFORM") == "offscreen");
    for (int i = 1; !requested && i < argc; ++i)
        requested = std::string_view(argv[i]) == "--no-window";
    if (!requested) return false;
    // Inherited by the version an update starts: the updater passes no argument, and on Windows resets the Qt platform.
    qputenv("PGN_HORIZON_HEADLESS", "1");
    qputenv("QT_QPA_PLATFORM", "offscreen");
    qputenv("PGN_HORIZON_NO_FIRST_RUN", "1");
    return true;
}

// `pgn open --no-window`: no page is ever drawn, so none is opened. Their programs and memory are left to the miner.
inline bool screenless()
{
    return qEnvironmentVariableIsSet("PGN_HORIZON_NO_FIRST_RUN") && QGuiApplication::platformName() == QStringLiteral("offscreen");
}
}
