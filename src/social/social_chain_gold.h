#pragma once
#include <QString>

namespace pgn::social {
// One Gold of the chain, as a full node reads it from the coinbases (Wallet > Explorer > Rewards).
struct ChainGold { int height{};QString block;qint64 time{};QString owner;double merit{-1}; };
} // namespace pgn::social
