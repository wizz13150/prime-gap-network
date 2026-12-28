#pragma once

#include <algorithm>
#include <string>
#include <string_view>

namespace pgn {

enum class MiningCardKind { invalid, cuda, opencl };

inline constexpr char lowerMiningCardChar(char c)
{
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
}

inline constexpr bool miningCardHex(char c)
{
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
}

inline constexpr MiningCardKind miningCardKind(std::string_view identity)
{
    const bool cuda = identity.starts_with("GPU-");
    if (identity.starts_with("OPENCL-PCI-")) {
        const auto pci = identity.substr(11);
        if (pci.size() != 12 || pci[4] != ':' || pci[7] != ':' || pci[10] != '.' ||
            (pci[8] != '0' && pci[8] != '1') || pci[11] < '0' || pci[11] > '7')
            return MiningCardKind::invalid;
        for (auto part : {pci.substr(0, 4), pci.substr(5, 2), pci.substr(8, 2)})
            if (!std::ranges::all_of(part, miningCardHex)) return MiningCardKind::invalid;
        return MiningCardKind::opencl;
    }
    if (!cuda && !identity.starts_with("OPENCL-UUID-")) return MiningCardKind::invalid;
    const auto uuid = identity.substr(cuda ? 4 : 12);
    if (uuid.size() != 36) return MiningCardKind::invalid;
    for (std::size_t i = 0; i < uuid.size(); ++i) {
        const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
        if (dash ? uuid[i] != '-' : !miningCardHex(cuda ? lowerMiningCardChar(uuid[i]) : uuid[i]))
            return MiningCardKind::invalid;
    }
    return cuda ? MiningCardKind::cuda : MiningCardKind::opencl;
}

inline constexpr bool isMiningCardIdentity(std::string_view identity)
{
    return miningCardKind(identity) != MiningCardKind::invalid;
}

inline constexpr bool isCudaMiningCardIdentity(std::string_view identity)
{
    return miningCardKind(identity) == MiningCardKind::cuda;
}

inline constexpr bool isMiningCardSelection(std::string_view identity, int architecture)
{
    if (architecture == 0) return miningCardKind(identity) == MiningCardKind::opencl;
    return (architecture == 75 || architecture == 86 || architecture == 89 || architecture == 120) &&
           isCudaMiningCardIdentity(identity);
}

inline std::string miningCardPathId(std::string_view identity)
{
    if (!isMiningCardIdentity(identity)) return {};
    std::string pathId(identity);
    std::ranges::replace(pathId, ':', '-');
    std::ranges::replace(pathId, '.', '-');
    return pathId;
}

inline std::string miningCardToken(std::string_view identity)
{
    const auto kind = miningCardKind(identity);
    if (kind == MiningCardKind::invalid) return {};
    auto token = kind == MiningCardKind::cuda ? std::string(identity.substr(4)) : miningCardPathId(identity);
    if (kind == MiningCardKind::cuda) std::erase(token, '-');
    std::ranges::transform(token, token.begin(), lowerMiningCardChar);
    return token;
}

inline std::string miningCardIdentityFromToken(std::string_view token)
{
    std::string identity(token);
    if (token.size() == 32) {
        for (auto position : {20, 16, 12, 8}) identity.insert(position, 1, '-');
        identity.insert(0, "GPU-");
    } else if (token.starts_with("opencl-uuid-")) {
        identity.replace(0, 12, "OPENCL-UUID-");
    } else if (token.size() == 23 && token.starts_with("opencl-pci-")) {
        identity.replace(0, 11, "OPENCL-PCI-");
        identity[15] = identity[18] = ':';
        identity[21] = '.';
    } else {
        return {};
    }
    return miningCardToken(identity) == token ? identity : std::string{};
}

} // namespace pgn
