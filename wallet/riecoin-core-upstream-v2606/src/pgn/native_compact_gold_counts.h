// MIT. Count commitments and canonical multiproofs for Gold audit receipts.
#pragma once

#include "native_compact_gold_profile.h"

#include <crypto/sha256.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

namespace pgn::core::compact_gold_audit {

using Hash = std::array<uint8_t, CSHA256::OUTPUT_SIZE>;
inline constexpr size_t PartitionCount = 100;
inline constexpr size_t TreeWidth = 128;
inline constexpr size_t SlotCount = 2;
inline constexpr size_t SamplesPerSlot = GoldAuditCentiles;
inline constexpr size_t MaximumFrontier = 1 + SlotCount*SamplesPerSlot*7;

using Counts = std::array<uint64_t, PartitionCount>;
using CountSalts = std::array<Hash, PartitionCount>;
using Partitions = std::array<std::array<uint8_t, SamplesPerSlot>, SlotCount>;
using SampleLeaves = std::array<std::array<Hash, SamplesPerSlot>, SlotCount>;
using Frontier = std::vector<Hash>;

struct ReportScope {
    Hash chain;
    Hash request;
};

namespace detail {

inline CSHA256 Domain(std::string_view name)
{
    CSHA256 writer;
    writer.Write(reinterpret_cast<const uint8_t*>(name.data()), name.size());
    const uint8_t separator = 0;
    writer.Write(&separator, 1);
    return writer;
}

inline Hash Final(CSHA256 writer)
{
    Hash result;
    writer.Finalize(result.data());
    return result;
}

inline void Put(CSHA256& writer, const Hash& value)
{
    writer.Write(value.data(), value.size());
}

inline Hash Parent(const Hash& left, const Hash& right)
{
    auto writer = Domain("PGN/GOLD/AUDIT-TREE/1");
    Put(writer,left);
    Put(writer,right);
    return Final(writer);
}

inline std::optional<std::array<unsigned, TreeWidth + 1>> Prefix(const Partitions& partitions)
{
    std::array<unsigned, TreeWidth + 1> prefix{};
    for (const auto& slot : partitions) {
        if (!std::ranges::is_sorted(slot) || std::adjacent_find(slot.begin(),slot.end()) != slot.end()
            || slot.back() >= PartitionCount) return {};
        for (auto index : slot) prefix[index+1] = 1;
    }
    for (size_t i = 1; i < prefix.size(); ++i) prefix[i] += prefix[i-1];
    return prefix;
}

} // namespace detail

inline Hash CountLeaf(const ReportScope& scope, uint8_t index, uint64_t count, const Hash& salt)
{
    auto writer = detail::Domain("PGN/GOLD/AUDIT-COUNT/1");
    detail::Put(writer,scope.chain);
    detail::Put(writer,scope.request);
    writer.Write(&index, 1);
    detail::Put(writer,salt);
    std::array<uint8_t,8> bytes{};
    for (size_t i = 0; i < bytes.size(); ++i) bytes[i] = static_cast<uint8_t>(count >> (8*i));
    writer.Write(bytes.data(), bytes.size());
    return detail::Final(writer);
}

class CountCommitment {
    std::array<Hash,2*TreeWidth> m_tree{};

    void Collect(Frontier& output, const std::array<unsigned, TreeWidth+1>& prefix,
                 size_t node, size_t begin, size_t end) const
    {
        if (end == begin+1 || prefix[begin] == prefix[end]) {
            output.push_back(m_tree[node]);
            return;
        }
        const size_t middle = (begin+end)/2;
        Collect(output,prefix,node*2,begin,middle);
        Collect(output,prefix,node*2+1,middle,end);
    }

public:
    CountCommitment(const ReportScope& scope, const Counts& counts, const CountSalts& salts)
    {
        for (size_t i = 0; i < PartitionCount; ++i)
            m_tree[TreeWidth+i] = CountLeaf(scope,static_cast<uint8_t>(i),counts[i],salts[i]);
        const auto pad = detail::Final(detail::Domain("PGN/GOLD/AUDIT-PAD/1"));
        std::fill(m_tree.begin()+TreeWidth+PartitionCount,m_tree.end(),pad);
        for (size_t i = TreeWidth-1; i > 0; --i) m_tree[i] = detail::Parent(m_tree[2*i],m_tree[2*i+1]);
    }

    const Hash& Root() const { return m_tree[1]; }

    std::optional<Frontier> Open(const Partitions& partitions) const
    {
        const auto prefix = detail::Prefix(partitions);
        if (!prefix) return {};
        Frontier result;
        result.reserve(MaximumFrontier);
        Collect(result,*prefix,1,0,TreeWidth);
        return result;
    }
};

// The order and shape are derived from the externally authenticated sample.
// This consumes hashes only, with no complete report or numeric count disclosure.
inline std::optional<SampleLeaves> VerifyOpening(const Hash& root, const Partitions& partitions,
                                                 std::span<const Hash> proof)
{
    const auto prefix = detail::Prefix(partitions);
    if (!prefix || proof.empty() || proof.size() > MaximumFrontier) return {};
    std::array<Hash,PartitionCount> opened{};
    size_t next = 0;
    const auto verify = [&](auto& self, size_t begin, size_t end) -> std::optional<Hash> {
        if (end == begin+1 || (*prefix)[begin] == (*prefix)[end]) {
            if (next == proof.size()) return {};
            const auto& hash = proof[next++];
            if (end == begin+1 && (*prefix)[begin] != (*prefix)[end]) opened[begin] = hash;
            return hash;
        }
        const size_t middle = (begin+end)/2;
        const auto left = self(self,begin,middle);
        if (!left) return {};
        const auto right = self(self,middle,end);
        if (!right) return {};
        return detail::Parent(*left,*right);
    };
    const auto measured = verify(verify,0,TreeWidth);
    if (!measured || *measured != root || next != proof.size()) return {};
    SampleLeaves result{};
    for (size_t slot = 0; slot < SlotCount; ++slot) {
        for (size_t index = 0; index < SamplesPerSlot; ++index)
            result[slot][index] = opened[partitions[slot][index]];
    }
    return result;
}

// The transcript signs these public digests. Counts and answers stay transient.
// The verifier must authenticate prior_block and seed_block independently.
struct SignedAuditScope {
    ReportScope report;
    Hash prior_block;
    Hash seed_block;
    Hash count_root;
    Hash scientific_root;
};

inline Hash AnswerCommitment(const SignedAuditScope& scope, uint8_t slot,
                             const std::array<uint8_t,SamplesPerSlot>& partitions,
                             const std::array<Hash,SamplesPerSlot>& samples)
{
    auto writer = detail::Domain("PGN/GOLD/AUDIT-ANSWER/1");
    detail::Put(writer,scope.report.chain);
    detail::Put(writer,scope.report.request);
    detail::Put(writer,scope.prior_block);
    detail::Put(writer,scope.seed_block);
    detail::Put(writer,scope.count_root);
    detail::Put(writer,scope.scientific_root);
    writer.Write(&slot,1);
    for (size_t i = 0; i < SamplesPerSlot; ++i) {
        writer.Write(&partitions[i],1);
        detail::Put(writer,samples[i]);
    }
    return detail::Final(writer);
}

} // namespace pgn::core::compact_gold_audit

