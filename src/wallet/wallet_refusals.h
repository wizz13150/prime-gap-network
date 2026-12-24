#pragma once
#include <QString>

// What Horizon itself answers before anything is asked to a wallet. A payment stopped by one of these has not left.
// "Displayed wallet changed; result discarded" is not one of them: the wallet had been asked.
namespace pgn::wallet::refusal {
inline constexpr char NotReady[] = "Verified loaded display wallet required";
inline constexpr char Selecting[] = "Wait for the wallet selection to finish";
inline constexpr char Busy[] = "Wait for the current wallet operation to finish";
inline constexpr char NoCookie[] = "Core RPC cookie is not ready";
inline constexpr char MiningBusy[] = "The wallet is already handling a request.";
inline bool beforeAsking(const QString& error)
{
    for (const auto* own : {NotReady, Selecting, Busy, NoCookie}) if (error == QLatin1String(own)) return true;
    return false;
}
// The wallet does something else for a few seconds: asking again soon is enough.
inline bool passing(const QString& error) { return error == QLatin1String(MiningBusy) || error == QLatin1String(Selecting) || error == QLatin1String(Busy); }
}
