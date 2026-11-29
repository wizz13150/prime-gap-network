#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>
#include <optional>

namespace pgn::core::audit_opening_candidate {

// Each possible Gold carrier height owns a disjoint page near the end of the
// scientific domain. The ordinary contiguous scheduler never enters these
// pages. Reserve assignments need only the already authenticated plan roster.
class GoldReserveLayout {
public:
    static constexpr uint64_t PageSize{8192};
    static constexpr uint64_t Size{(uint64_t{std::numeric_limits<int32_t>::max()} + 1) * PageSize};

    static std::optional<GoldReserveLayout> ForDomain(uint64_t domain_end)
    {
        if (domain_end <= Size) return {};
        return GoldReserveLayout{domain_end - Size};
    }

    uint64_t OrdinaryLimit() const { return m_first; }

    uint32_t RoundLimit(uint32_t planned, uint64_t actors) const
    {
        if (!actors) return planned;
        return uint32_t(std::min<uint64_t>(uint64_t{planned} + PageSize / actors,
                                           std::numeric_limits<uint32_t>::max()));
    }

    std::optional<uint64_t> Range(int32_t height, uint32_t planned, uint32_t round,
                                  uint64_t actors, uint64_t lane) const
    {
        if (height < 0 || lane >= actors || round < planned || round >= RoundLimit(planned, actors)) return {};
        return m_first + uint64_t(height) * PageSize + uint64_t(round - planned) * actors + lane;
    }

private:
    explicit GoldReserveLayout(uint64_t first) : m_first{first} {}
    uint64_t m_first;
};

} // namespace pgn::core::audit_opening_candidate
