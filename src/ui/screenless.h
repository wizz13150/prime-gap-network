#pragma once

#include <QGuiApplication>

namespace pgn::ui {
// `pgn open --no-window`: no page is ever drawn, so none is opened. Their programs and memory are left to the miner.
inline bool screenless()
{
    return qEnvironmentVariableIsSet("PGN_HORIZON_NO_FIRST_RUN") && QGuiApplication::platformName() == QStringLiteral("offscreen");
}
}
