#pragma once
#include <QJsonObject>
#include <atomic>
namespace pgn::ui {
// The confirmations a mined coin needs before it can be spent: 101 at first, fewer from a date of the chain on. The node
// says it with every balance (getbalances, reward_confirmations); a node before that rule says nothing, and it is 101.
inline std::atomic<int> walletRewardConfirmationsRead{101};
inline std::atomic<qint64> walletRewardConfirmationsSinceRead{0};
inline int walletRewardConfirmations() { return walletRewardConfirmationsRead; }
// The median time of the chain from which they are fewer; 0: they are not.
inline qint64 walletRewardConfirmationsSince() { return walletRewardConfirmationsSinceRead; }
inline void readWalletRewardConfirmations(const QJsonObject& mine)
{
    const auto needed = mine.value("reward_confirmations").toInt();
    if (needed < 1 || needed > 101) return; // a reading still under way changes nothing
    walletRewardConfirmationsRead = needed;
    walletRewardConfirmationsSinceRead = needed == 101 ? 0 : mine.value("reward_confirmations_since").toInteger();
}
}
