// Copyright (c) 2026 The PGN developers. MIT.
#pragma once

#include <crypto/sha256.h>
#include <pgn/committed_gap.h>
#include <pgn/evidence_name.h>
#include <sync.h>
#include <uint256.h>

#include <map>
#include <optional>
#include <span>
#include <stdexcept>
#include <utility>

namespace pgn::core {
// The gaps whose certificate this process has already checked. Their mathematics depends on the bytes of the
// certificate and on the limits alone, not on the chain: it can be done while the block waits its turn, on another
// core. Only a success is kept, under a hash of all of it. Who owns the gap, in which report it stands and the merit
// asked for that day are judged every time, by the ordinary verification.
class CertifiedGapMemory {
public:
    // Everything but the bytes that the verdict depends on.
    struct Rules {
        EncodingLimits encoding;
        CertifiedGapLimits scientific;
        LogAccuracy accuracy;
        ArithmeticLimits arithmetic;
    };
    // A full block carries some hundreds of rosettes, and some tens of blocks wait at most.
    static constexpr std::size_t GENERATION{16384};

    static uint256 Key(const uint256& certificate, const Rules& rules)
    {
        CSHA256 hash;
        const auto numbers = [&](auto... values) {
            for (const uint64_t value : {static_cast<uint64_t>(values)...}) {
                unsigned char out[8];
                for (int i = 0; i < 8; ++i) out[i] = static_cast<unsigned char>(value >> (8 * i));
                hash.Write(out, sizeof(out));
            }
        };
        const auto& [encoding, scientific, accuracy, arithmetic] = rules;
        numbers(encoding.max_records, encoding.max_encoded_bytes, encoding.max_integer_bytes, encoding.max_segments,
                scientific.endpoint_limits.max_integer_bits, scientific.endpoint_limits.max_nodes,
                scientific.endpoint_limits.max_factors_per_node, scientific.max_interior_positions,
                accuracy.fractional_bits, accuracy.series_terms,
                arithmetic.max_input_bits, arithmetic.max_fractional_bits, arithmetic.max_series_terms);
        hash.Write(certificate.data(), certificate.size());
        uint256 key;
        hash.Finalize(key.data());
        return key;
    }

    std::optional<CheckedGap> Find(const uint256& key)
    {
        LOCK(m_mutex);
        if (const auto found = m_recent.find(key); found != m_recent.end()) return found->second;
        const auto found = m_older.find(key);
        if (found == m_older.end()) return {};
        const auto gap = found->second;
        Insert(key, gap);
        return gap;
    }

    bool Knows(const uint256& certificate, const Rules& rules)
    {
        const auto key = Key(certificate, rules);
        LOCK(m_mutex);
        return m_recent.contains(key) || m_older.contains(key);
    }

    // The whole mathematics, unless it is known. Empty: these bytes prove no gap within these limits.
    // `certificate` is EvidenceName::OfCertificate of these very bytes.
    std::optional<CheckedGap> Check(std::span<const uint8_t> bytes, const uint256& certificate, const Rules& rules)
    {
        const auto key = Key(certificate, rules);
        if (auto known = Find(key)) return known;
        try {
            auto gap = CheckGap(decodeCertifiedGap(bytes, {rules.encoding, rules.scientific}), rules.scientific,
                                rules.accuracy, rules.arithmetic);
            LOCK(m_mutex);
            m_rules = rules;
            if (gap) Insert(key, *gap);
            return gap;
        } catch (const std::invalid_argument&) {
            return {};
        }
    }

    // The limits of the last block judged: what a block that waits is made ready for. Wrong ones cost that work and
    // nothing else, since the limits are part of the key.
    std::optional<Rules> LastRules()
    {
        LOCK(m_mutex);
        return m_rules;
    }

    static CertifiedGapMemory& Instance()
    {
        static CertifiedGapMemory memory;
        return memory;
    }

private:
    void Insert(const uint256& key, const CheckedGap& gap) EXCLUSIVE_LOCKS_REQUIRED(m_mutex)
    {
        if (m_recent.size() >= GENERATION) m_older = std::exchange(m_recent, {});
        m_recent.emplace(key, gap);
    }
    Mutex m_mutex;
    std::map<uint256, CheckedGap> m_recent GUARDED_BY(m_mutex), m_older GUARDED_BY(m_mutex);
    std::optional<Rules> m_rules GUARDED_BY(m_mutex);
};
} // namespace pgn::core
