// Copyright (c) 2026 The PGN developers. MIT.
#pragma once

#include "gold_rosette_payout.h"
#include <crypto/sha256.h>
#include <pgn/evidence_name.h>
#include <pgn/scientific_fact.h>
#include <sync.h>

#include <map>
#include <optional>
#include <span>
#include <utility>

namespace pgn::core {
// The rosette proofs this process has already verified, as Core keeps the signatures and scripts it has verified. One
// proof is asked for four times: when its block arrives, when that block is connected, and twice again for the block
// that pays it. Only a success is kept, under a hash of everything the verdict depends on: the whole context (chain,
// range, report root, target, every limit) and every byte of the evidence. A miss is verified as before.
class GoldRosetteProofCache {
public:
    struct Verified {
        uint256 gap_id;
        GoldRosetteTier tier;
    };
    // A full block carries some hundreds of rosettes; a few blocks are enough.
    static constexpr std::size_t GENERATION{4096};

    static std::optional<uint256> Key(const ScientificFactContext& context, const EvidenceName& evidence)
    {
        const auto work = ScientificWorkIdentity(context);
        if (!work) return {};
        uint256 key;
        CSHA256().Write(work->data(), work->size()).Write(evidence.all.data(), evidence.all.size()).Finalize(key.data());
        return key;
    }

    std::optional<Verified> Find(const uint256& key)
    {
        LOCK(m_mutex);
        if (const auto found = m_recent.find(key); found != m_recent.end()) return found->second;
        const auto found = m_older.find(key);
        if (found == m_older.end()) return {};
        const auto verified = found->second;
        Insert(key, verified);
        return verified;
    }

    void Keep(const uint256& key, const Verified& verified)
    {
        LOCK(m_mutex);
        Insert(key, verified);
    }

    static GoldRosetteProofCache& Instance()
    {
        static GoldRosetteProofCache cache;
        return cache;
    }

private:
    void Insert(const uint256& key, const Verified& verified) EXCLUSIVE_LOCKS_REQUIRED(m_mutex)
    {
        if (m_recent.size() >= GENERATION) m_older = std::exchange(m_recent, {});
        m_recent.emplace(key, verified);
    }
    Mutex m_mutex;
    std::map<uint256, Verified> m_recent GUARDED_BY(m_mutex), m_older GUARDED_BY(m_mutex);
};
} // namespace pgn::core
