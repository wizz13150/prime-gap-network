// Copyright (c) 2026 The PGN developers. MIT.
// A rosette judged with a remembered gap gets the answer it got when everything was calculated again each time: that
// calculation is written here as it was, and both are asked about true proofs, damaged ones and every kind of target.
#include <pgn/canonical_encoding.h>
#include <pgn/certified_gap_builder.h>
#include <pgn/gold_rosette_claim.h>

#include <cstdio>
#include <cstdlib>
#include <functional>
#include <random>

using namespace pgn::core;

const std::function<std::string(const char*)> G_TRANSLATION_FUN{nullptr};

namespace {
int checks{0};
void Need(bool held, const char* what)
{
    ++checks;
    if (held) return;
    std::printf("FAIL certified gap memory: %s (check %d)\n", what, checks);
    std::exit(1);
}

std::optional<GoldRosetteClaim> Before(ScientificFactContext context, const EncodedCommittedGapEvidence& encoded, const CScript& recipient)
{
    if (recipient.empty() || recipient.IsUnspendable()) return {};
    try {
        const auto gap = decodeCertifiedGap(encoded.scientific_bytes, {context.proof_encoding, context.policy.scientific});
        const auto& denominator = context.policy.target_denominator;
        auto target = context.policy.target_numerator;
        if (denominator <= 0 || target <= 3 * denominator) return {};
        const auto compare = [&](const Integer& threshold) {
            return compareMerit(gap.lower, gap.gap, threshold, denominator, context.policy.accuracy, context.policy.arithmetic);
        };
        if (compare(target) != MeritDecision::Below) return {};
        for (const auto tier : {GoldRosetteTier::Silver, GoldRosetteTier::Bronze, GoldRosetteTier::Rust}) {
            target -= denominator;
            const auto decision = compare(target);
            if (decision == MeritDecision::Indeterminate) return {};
            if (decision == MeritDecision::Meets) {
                context.policy.target_numerator = target;
                const auto checked = VerifyScientificEvidence(context, encoded);
                if (!checked.evidence) return {};
                return GoldRosetteClaim{checked.evidence->Key(), tier, recipient};
            }
        }
    } catch (const std::invalid_argument&) {
    }
    return {};
}

Digest Sha(std::span<const uint8_t> bytes)
{
    Digest out;
    CSHA256().Write(bytes.data(), bytes.size()).Finalize(out.data());
    return out;
}
}

int main()
{
    ScientificFactContext context{};
    context.chain = uint256::ONE;
    context.policy.encoding = {1000, 100000, 32, 4096};
    context.policy.scientific = {{256, 64, 16}, 100000};
    context.policy.arithmetic = {1024, 256, 256};
    context.policy.accuracy = {192, 128};
    context.policy.target_denominator = 65536;
    context.proof_encoding = {100000, 100000, 32, 4096};
    const CScript owner = CScript{} << OP_TRUE;
    std::mt19937_64 random{20270101};
    int accepted{0}, refused{0};
    const auto same = [&](const ScientificFactContext& asked, const EncodedCommittedGapEvidence& proof) {
        const auto was = Before(asked, proof, owner), now = VerifyGoldRosetteEvidence(asked, proof, owner);
        Need(was.has_value() == now.has_value(), "another answer");
        Need(!was || (was->gap_id == now->gap_id && was->tier == now->tier && was->recipient == now->recipient), "another claim");
        ++(was ? accepted : refused);
        return was.has_value();
    };
    // Two gaps of the public chain.
    for (const auto& [lower, gap] : {std::pair{Integer{"148194308691316786291"}, Integer{1008}},
                                     std::pair{Integer{"148194308691316903357"}, Integer{1012}}}) {
        context.range = {Digest{1}, lower - 1000, Integer{250000}, 4};
        const auto built = buildBoundedCertifiedGap(lower, gap, context.policy.scientific);
        Need(built.evidence.has_value(), "the gap is not built");
        std::vector<SegmentResult> segments{{0, {{lower, gap, 1}}}, {1, {}}, {2, {}}, {3, {}}};
        context.report_root = commitRange(context.range, segments, context.policy.encoding, Sha).root;
        const EncodedCommittedGapEvidence proof{encodeSegment(context.range, segments[0], context.policy.encoding),
            proveSegment(context.range, segments, 0, context.policy.encoding, Sha), 0,
            encodeCertifiedGap(*built.evidence, {context.proof_encoding, context.policy.scientific})};

        // Every target around the merit, in hundredths, a fresh memory entry the first time and the kept one after it.
        int kept{0};
        for (int target = 1800; target <= 2700; target += 7) {
            context.policy.target_numerator = Integer{target} * 65536 / 100;
            kept += same(context, proof);
        }
        Need(kept > 30, "no rosette at all");
        context.policy.target_numerator = Integer{23} * 65536;
        Need(same(context, proof), "a rosette below its target");
        const CertifiedGapMemory::Rules rules{context.proof_encoding, context.policy.scientific, context.policy.accuracy, context.policy.arithmetic};
        auto& memory = CertifiedGapMemory::Instance();
        Need(memory.Knows(EvidenceName::OfCertificate(proof.scientific_bytes), rules) && memory.LastRules(), "the gap is not remembered");
        const auto known = memory.Find(CertifiedGapMemory::Key(EvidenceName::OfCertificate(proof.scientific_bytes), rules));
        Need(known && known->Lower() == lower && known->Gap() == gap, "another gap is remembered");

        // Damage: one byte of the certificate, of the segment, of the path; another range, root, record, limit.
        for (int round = 0; round < 1500; ++round) {
            auto broken = proof;
            auto asked = context;
            switch (round % 8) {
            case 0: case 1: case 2: broken.scientific_bytes[random() % broken.scientific_bytes.size()] ^= uint8_t(1 + random() % 255); break;
            case 3: broken.segment_bytes[random() % broken.segment_bytes.size()] ^= uint8_t(1 + random() % 255); break;
            case 4: broken.inclusion.siblings[random() % broken.inclusion.siblings.size()][random() % 32] ^= uint8_t(1 + random() % 255); break;
            case 5: broken.scientific_bytes.resize(random() % broken.scientific_bytes.size()); break;
            case 6: asked.report_root[random() % 32] ^= 1; break;
            case 7:
                switch (random() % 7) {
                case 0: asked.range.start += 1; break;
                case 1: broken.record_index = 1; break;
                case 2: asked.policy.scientific.max_interior_positions = random() % 2000; break;
                case 3: asked.policy.scientific.endpoint_limits.max_integer_bits = random() % 80; break;
                case 4: asked.policy.arithmetic.max_input_bits = random() % 80; break;
                case 5: asked.policy.accuracy.fractional_bits = random() % 300; break;
                case 6: asked.policy.accuracy.series_terms = random() % 300; break;
                }
            }
            same(asked, broken);
            if (const auto gap_read = memory.Find(CertifiedGapMemory::Key(EvidenceName::OfCertificate(broken.scientific_bytes),
                    {asked.proof_encoding, asked.policy.scientific, asked.policy.accuracy, asked.policy.arithmetic})))
                Need(gap_read->Lower() == lower && gap_read->Gap() == gap, "a damaged certificate is remembered as another gap");
        }
        Need(same(context, proof), "the true proof after the damaged ones");
    }
    Need(accepted > 60 && refused > 1000, "nothing was compared");
    std::printf("PASS certified gap memory: %d checks, %d accepted, %d refused\n", checks, accepted, refused);
}
