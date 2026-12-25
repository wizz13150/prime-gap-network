#pragma once
#include <QList>
#include <QString>

namespace pgn::social {
// One Gold of the chain, as a full node reads it from the coinbases (Wallet > Explorer > Rewards).
// rosettes: Gold, Silver, Bronze and Rust paid to its ticket so far, the counts of tab 02; empty when unknown.
inline constexpr double MeritRecordFloor=30.0;  // a best merit below this is a plain Gold
// judged: the reader of the chain already knows whether this is the miner's first Gold and the best merit before it
// (below zero when there was none), so that a few Golds are enough. Otherwise the whole list says it.
struct ChainGold { int height{};QString block;qint64 time{};QString owner;double merit{-1};QList<int> rosettes;qint64 gap{-1};
    bool judged{},first{};double best{-1};bool recordsOnly{};
    QString ticket{};  // its number, once the report of the Gold has settled
    bool operator==(const ChainGold&)const=default; };
} // namespace pgn::social
