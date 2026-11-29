#pragma once
#include <uint256.h>
namespace pgn::core {
inline constexpr uint64_t GoldTestnetWindow=10000;
bool UsesGoldTestnet(const uint256& chain);
}
