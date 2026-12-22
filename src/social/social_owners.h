#pragma once
#include <QSet>
#include <QString>

namespace pgn::social {
// The owners of the chat: the keys whose decisions every Horizon accepts without asking who allowed them. Everything
// else (administrators, moderators, custom roles) descends from them through signed decisions (social_governance.h).
//
// A key is the chat identity of a person on one PC ("0014" and 40 hexadecimal characters, shown under the name in
// the members' column). Someone who writes from two PCs has two keys, and both are listed.
//
// EMPTY ON PURPOSE (22 Dec 2026): Alex asked for three owners, himself (profile "Wizz"), Robert ("Rob44444uk") and
// Ben ("Benxy"). Their keys are written here only once Alex has confirmed each of them; a guessed key would hand
// the chat to a stranger. While the list is empty nobody governs and the chat behaves as in Beta 142.
inline const QSet<QString>& chatOwners(){
    static const QSet<QString> owners{
    };
    return owners;
}
} // namespace pgn::social
