#pragma once

#include <QByteArray>
#include <string_view>

// One source, two programs: Horizon with its window, and the one of PGN CLI and PGN headless, which never draws a page
// (PGN_WITHOUT_WINDOW). The first knows nothing of the second, except how to answer the Beta 153, which held both.
namespace pgn::ui {
#ifdef PGN_WITHOUT_WINDOW
constexpr bool screenless() { return true; }

// Before QApplication: the pages are neither drawn nor opened. Their memory is left to the miner.
inline void prepareScreenless()
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    qputenv("PGN_HORIZON_NO_FIRST_RUN", "1");
}
#else
constexpr bool screenless() { return false; }

// The service of a Beta 153 opens the next version this way. Refused at once: its updater then keeps the 153.
inline bool askedWithoutWindow(int argc, char** argv)
{
    bool asked = qEnvironmentVariableIsSet("PGN_HORIZON_HEADLESS");
    for (int i = 1; !asked && i < argc; ++i) asked = std::string_view(argv[i]) == "--no-window";
    return asked;
}
#endif
}
