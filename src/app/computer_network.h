#pragma once
#include <QNetworkInterface>

namespace pgn::app {

// True when no network card of this computer holds a usable address.
inline bool computerOffline()
{
    const auto interfaces = QNetworkInterface::allInterfaces();
    if (interfaces.isEmpty()) return false;
    for (const auto& card : interfaces) {
        const auto flags = card.flags();
        if (!flags.testFlag(QNetworkInterface::IsUp) || !flags.testFlag(QNetworkInterface::IsRunning) ||
            flags.testFlag(QNetworkInterface::IsLoopBack)) continue;
        for (const auto& entry : card.addressEntries())
            if (!entry.ip().isLoopback() && !entry.ip().isLinkLocal()) return false;
    }
    return true;
}

} // namespace pgn::app
