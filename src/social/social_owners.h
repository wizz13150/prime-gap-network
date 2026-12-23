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
// EMPTY ON PURPOSE (23 Dec 2026): Alex asked for three owners, himself (miner "Wizz"), Robert ("Rob44444uk") and Ben
// ("Benxy"). Their mining scripts are written here only once Alex has confirmed each of them; a guessed one would
// hand the chat to a stranger. While both lists are empty nobody governs and the chat behaves as in Beta 142.
inline const QSet<QString>& chatOwnerMiners(){
    static const QSet<QString> miners{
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
