#pragma once
#include <QString>

// What Horizon itself answers before anything is asked to a wallet. A payment stopped by one of these has not left.
// "Displayed wallet changed; result discarded" is not one of them: the wallet had been asked.
namespace pgn::wallet {
// What Horizon and its node sign themselves starts with one of these. Nobody can be led to sign such a text by hand.
inline bool reservedStatement(const QString& text)
{
    const auto shown = text.trimmed();
    return shown.startsWith(QLatin1String("PGN/"), Qt::CaseInsensitive) || shown.startsWith(QLatin1String("PGN node load"), Qt::CaseInsensitive);
}
// The wallet with which this computer's node signs its tickets and audits (gold_gateway_server.py, provision_owned_work).
// It holds no coin of the user. A passphrase on it would stop them all.
inline bool signsForTheNode(const QString& wallet) { return wallet == QLatin1String("horizon-work"); }
}
namespace pgn::wallet::refusal {
inline constexpr char NotReady[] = "Verified loaded display wallet required";
inline constexpr char Selecting[] = "Wait for the wallet selection to finish";
inline constexpr char Busy[] = "Wait for the current wallet operation to finish";
inline constexpr char NoCookie[] = "Core RPC cookie is not ready";
inline constexpr char MiningBusy[] = "The wallet is already handling a request.";
inline constexpr char Changed[] = "Displayed wallet changed; result discarded";
inline bool beforeAsking(const QString& error)
{
    for (const auto* own : {NotReady, Selecting, Busy, NoCookie}) if (error == QLatin1String(own)) return true;
    return false;
}
// The wallet does something else for a few seconds: asking again soon is enough.
inline bool passing(const QString& error) { return error == QLatin1String(MiningBusy) || error == QLatin1String(Selecting) || error == QLatin1String(Busy); }
}
