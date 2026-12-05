// Distributed under the MIT software license, see COPYING.
#pragma once

#include <crypto/common.h>
#include <uint256.h>

#include <array>
#include <cstdint>
#include <optional>

namespace pgn::core::compact_gold_audit {

struct GoldPlanState {
    int32_t plan_height;
    std::optional<int32_t> lease_carrier_height;
    bool operator==(const GoldPlanState&) const = default;
};

inline uint256 EncodeGoldPlanState(const GoldPlanState& state)
{
    std::array<unsigned char, 32> bytes{};
    WriteLE32(bytes.data(), uint32_t(state.plan_height) + 1);
    if (state.lease_carrier_height) WriteLE32(bytes.data() + 4, uint32_t(*state.lease_carrier_height) + 1);
    return uint256{bytes};
}

inline std::optional<GoldPlanState> DecodeGoldPlanState(const uint256& work, int32_t at_height)
{
    if (at_height < 0) return {};
    const uint32_t plan = ReadLE32(work.begin());
    const uint32_t carrier = ReadLE32(work.begin() + 4);
    if (!plan || plan - 1 > uint32_t(at_height) || carrier == 1 ||
        (carrier && carrier - 1 > uint32_t(at_height))) return {};
    const GoldPlanState state{int32_t(plan - 1), carrier ? std::optional{int32_t(carrier - 1)} : std::nullopt};
    if (EncodeGoldPlanState(state) != work) return {};
    return state;
}

} // namespace pgn::core::compact_gold_audit
