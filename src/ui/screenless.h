#pragma once

#include <QGuiApplication>

namespace pgn::ui {
#ifdef Q_OS_LINUX
inline bool screenlessRequested(int argc, char* const argv[])
{
    if (!qEnvironmentVariableIsSet("PGN_HORIZON_NO_FIRST_RUN")) return false;
    auto platform = qgetenv("QT_QPA_PLATFORM");
    for (int i = 1; i + 1 < argc; ++i) {
        const QByteArrayView argument(argv[i]);
        if (argument == "-platform" || argument == "--platform") platform = argv[++i];
    }
    return platform == "offscreen" || platform.startsWith("offscreen:");
}
#endif

// `pgn open --no-window`: no page is ever drawn, so none is opened. Their programs and memory are left to the miner.
inline bool screenless()
{
    return qEnvironmentVariableIsSet("PGN_HORIZON_NO_FIRST_RUN") && QGuiApplication::platformName() == QStringLiteral("offscreen");
}
}
