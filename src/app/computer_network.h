#pragma once
#include <QElapsedTimer>
#include <QNetworkInterface>

namespace pgn::app {

// True when no network card of this computer holds a usable address.
inline bool computerOfflineNow()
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

// The same answer, read again at most every five seconds. Listing the network cards
// costs a system call per card, and the window asks on every Light Miner problem message.
// Called from the window's thread only.
inline bool computerOffline()
{
    static QElapsedTimer age;
    static bool offline = false;
    if (!age.isValid() || age.elapsed() >= 5000) {
        offline = computerOfflineNow();
        age.start();
    }
    return offline;
}

} // namespace pgn::app
