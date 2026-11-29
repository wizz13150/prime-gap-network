#pragma once

#include <uint256.h>

namespace pgn::core {
inline bool IsHorizonC3Testnet(const uint256& chain)
{
    static const auto genesis = *uint256::FromHex("6b37eca1543ec104d36f594c32d4a953b39899b8ba97bdf15ad8c06cfaefe931");
    return chain == genesis;
}
}
