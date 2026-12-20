#pragma once
#include <QList>
#include <QString>

namespace pgn::social {
// One Gold of the chain, as a full node reads it from the coinbases (Wallet > Explorer > Rewards).
// rosettes: Gold, Silver, Bronze and Rust paid to its ticket so far, the counts of tab 02; empty when unknown.
struct ChainGold { int height{};QString block;qint64 time{};QString owner;double merit{-1};QList<int> rosettes;qint64 gap{-1}; };
} // namespace pgn::social
