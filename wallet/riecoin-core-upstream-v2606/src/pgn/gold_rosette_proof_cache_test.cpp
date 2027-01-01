// Copyright (c) 2026 The PGN developers. MIT.
#include <pgn/gold_rosette_proof_cache.h>

#include <cstdio>
#include <cstdlib>
#include <functional>
#include <set>
#include <vector>

using namespace pgn::core;

const std::function<std::string(const char*)> G_TRANSLATION_FUN{nullptr};

static void Need(bool held, const char* what)
{
    if (held) return;
    std::printf("rosette proof cache: %s\n", what);
    std::exit(1);
}

int main()
{
    ScientificFactContext context{};
    context.chain = uint256::ONE;
    context.range = {Digest{1}, Integer{1480} * 1000000, Integer{25000}, 100};
    context.report_root = Digest{2};
    context.policy.encoding = {1000, 100000, 32, 4096};
    context.policy.scientific = {{256, 8, 8}, 100000};
    context.policy.arithmetic = {1024, 256, 256};
    context.policy.accuracy = {192, 128};
    context.policy.target_numerator = 30;
    context.policy.target_denominator = 1;
    context.proof_encoding = {1000, 100000, 32, 4096};
    EncodedCommittedGapEvidence proof{{1, 2, 3}, {4, {Digest{5}, Digest{6}}}, 7, {8, 9}};
    const auto key = GoldRosetteProofCache::Key(context, EvidenceName::Of(proof));
    Need(key && key == GoldRosetteProofCache::Key(context, EvidenceName::Of(proof)), "the same proof has one name");

    // Nothing the verdict depends on can change without changing the name.
    std::set<uint256> names{*key};
    std::size_t changes{0};
    const auto context_change = [&](const std::function<void(ScientificFactContext&)>& change) {
        auto other = context;
        change(other);
        const auto name = GoldRosetteProofCache::Key(other, EvidenceName::Of(proof));
        Need(name && names.insert(*name).second, "a change of context keeps the name");
        ++changes;
    };
    const auto proof_change = [&](const std::function<void(EncodedCommittedGapEvidence&)>& change) {
        auto other = proof;
        change(other);
        const auto name = GoldRosetteProofCache::Key(context, EvidenceName::Of(other));
        Need(name && names.insert(*name).second, "a change of evidence keeps the name");
        ++changes;
    };
    context_change([](auto& c) { c.chain = uint256{2}; });
    context_change([](auto& c) { c.range.ticket_id[31] ^= 1; });
    context_change([](auto& c) { c.range.start += 1; });
    context_change([](auto& c) { c.range.length += 1; });
    context_change([](auto& c) { c.range.segments += 1; });
    context_change([](auto& c) { c.report_root[0] ^= 1; });
    context_change([](auto& c) { c.policy.target_numerator += 1; });
    context_change([](auto& c) { c.policy.target_denominator += 1; });
    context_change([](auto& c) { c.policy.encoding.max_records += 1; });
    context_change([](auto& c) { c.policy.scientific.max_interior_positions += 1; });
    context_change([](auto& c) { c.policy.scientific.endpoint_limits.max_nodes += 1; });
    context_change([](auto& c) { c.policy.arithmetic.max_series_terms += 1; });
    context_change([](auto& c) { c.policy.accuracy.fractional_bits += 1; });
    context_change([](auto& c) { c.proof_encoding.max_encoded_bytes += 1; });
    proof_change([](auto& p) { p.segment_bytes[2] ^= 1; });
    proof_change([](auto& p) { p.segment_bytes.push_back(4); });
    proof_change([](auto& p) { p.inclusion.index += 1; });
    proof_change([](auto& p) { p.inclusion.siblings[1][0] ^= 1; });
    proof_change([](auto& p) { p.inclusion.siblings.pop_back(); });
    proof_change([](auto& p) { p.record_index += 1; });
    proof_change([](auto& p) { p.scientific_bytes[1] ^= 1; });
    proof_change([](auto& p) { p.scientific_bytes.clear(); });

    GoldRosetteProofCache cache;
    Need(!cache.Find(*key), "nothing is known before it is verified");
    cache.Keep(*key, {uint256{9}, GoldRosetteTier::Bronze});
    const auto found = cache.Find(*key);
    Need(found && found->gap_id == uint256{9} && found->tier == GoldRosetteTier::Bronze, "a verified proof is known");
    const auto other = [](std::size_t n) {
        uint256 name{3};
        for (int i = 0; i < 8; ++i) name.data()[8 + i] = static_cast<unsigned char>(n >> (8 * i));
        return name;
    };
    for (std::size_t n = 0; n < GoldRosetteProofCache::GENERATION; ++n) cache.Keep(other(n), {uint256{1}, GoldRosetteTier::Rust});
    Need(cache.Find(*key).has_value(), "a proof in use outlives one generation");
    for (std::size_t n = 0; n < 3 * GoldRosetteProofCache::GENERATION; ++n) cache.Keep(other(n + 10000000), {uint256{1}, GoldRosetteTier::Rust});
    Need(!cache.Find(*key), "the memory is bounded");
    std::printf("rosette proof cache: ok, %zu changes seen\n", changes);
}
