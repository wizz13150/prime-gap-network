// Copyright (c) 2026 The PGN developers. MIT.
#pragma once

#include <crypto/sha256.h>
#include <pgn/committed_gap.h>
#include <uint256.h>

#include <cstdint>
#include <span>

namespace pgn::core {
// The evidence of one claim under two hashes: of its certificate, and of all of it. The same bytes are asked for
// several times, and hashing them is most of the work once their proof is known: who holds evidence that nobody can
// change any more makes its name once.
struct EvidenceName {
    uint256 certificate;
    uint256 all;

    static uint256 OfCertificate(std::span<const uint8_t> bytes)
    {
        uint256 name;
        CSHA256().Write(bytes.data(), bytes.size()).Finalize(name.data());
        return name;
    }

    static EvidenceName Of(const EncodedCommittedGapEvidence& encoded)
    {
        EvidenceName name{OfCertificate(encoded.scientific_bytes), {}};
        CSHA256 hash;
        const auto number = [&](uint64_t value) {
            unsigned char bytes[8];
            for (int i = 0; i < 8; ++i) bytes[i] = static_cast<unsigned char>(value >> (8 * i));
            hash.Write(bytes, sizeof(bytes));
        };
        number(encoded.segment_bytes.size());
        hash.Write(encoded.segment_bytes.data(), encoded.segment_bytes.size());
        number(encoded.inclusion.index);
        number(encoded.inclusion.siblings.size());
        for (const auto& sibling : encoded.inclusion.siblings) hash.Write(sibling.data(), sibling.size());
        number(encoded.record_index);
        hash.Write(name.certificate.data(), name.certificate.size());
        hash.Finalize(name.all.data());
        return name;
    }
};
} // namespace pgn::core
