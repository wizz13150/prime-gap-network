#pragma once
#include <QSet>
#include <QString>

namespace pgn::social {
// The owners of the chat: those whose decisions every Horizon accepts without asking who allowed them. Everything
// else (administrators, moderators, custom roles) descends from them through signed decisions (social_governance.h).
//
// An owner is a MINER, not a computer. A miner is named here by one of its codes that never changes: a script it
// mined with ("0014" and 40 hexadecimal characters, the one the leaderboard lists for it). The chain says which chat
// codes speak for that miner today, and Horizon follows it:
//   - the same person on three computers is one owner, whichever of their chat codes they write with;
//   - when a chat code is renewed (profile menu, Renew), the old code stops speaking for the miner: a copy of it
//     stolen with a computer decides nothing any more. Renewing needs the miner's wallet, which a computer that only
//     imported the chat code does not have;
//   - the owner then says, in Chat settings > Roles > Owners, which code was theirs and until when, and what it had
//     decided until then stays in force under the new code (social_governance.h, "heir").
//
// The three owners: Alex, Robert and Ben. Alex was shown the three lines below (name in the ranking, identifier,
// mining script) and confirmed them on 23 Dec 2026 at 03:00. Each line is the script the miner mines with, as the
// public ranking of the testnet 551f12d3 lists it at height 874 next to the miner's name and identifier.
// ONE line for one person: two lines for the same miner would give that person two voices out of three.
// With both lists empty nobody governs and the chat behaves as in Beta 142.
inline const QSet<QString>& chatOwnerMiners(){
    static const QSet<QString> miners{
        "0014ee5fe2c000fae8b2573d4f80fd08e919509a7198",   // Alex: miner "wizz-rtx", identifier 9fd0b2d3...8a6671
        "0014a43236e5c075e6a142aabe34261a32c2a6c857e6",   // Robert: miner "Rob44444uk", identifier 10df31f4...c46dbf
        "0014592e0de080ddb2aba19b9a1423a25b4e9cd039f9",   // Ben: miner "Benxy", identifier cc9ebe52...e7c48b
    };
    return miners;
}
// Chat codes that are owners by themselves, whatever the chain says. Kept for trials; empty in a release.
inline const QSet<QString>& chatOwners(){
    static const QSet<QString> owners{
    };
    return owners;
}
} // namespace pgn::social
