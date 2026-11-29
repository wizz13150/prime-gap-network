// Included beside the existing certificate codec to share its exact limits and headers.
#include <array>

namespace pgn::core {
namespace {
constexpr std::string_view compact_domain{"PGN certified gap V2"};

bool SameWitness(const CompositeWitness& left, const CompositeWitness& right)
{
    return left.kind == right.kind && left.value == right.value;
}

std::vector<CompositeWitness> DefaultWitnesses(const Integer& lower, uint64_t count)
{
    constexpr std::array<unsigned, 12> primes{37,31,29,23,19,17,13,11,7,5,3,2};
    std::vector<CompositeWitness> expected(count, {CompositeWitnessKind::StrongTestFailure, 2});
    for (const auto prime : primes) {
        const auto remainder = ((lower + 1) % prime).convert_to<unsigned>();
        const auto first = remainder == 0 ? 0 : prime - remainder;
        uint64_t index = first;
        if (lower + 1 + index <= prime) index += prime;
        for (; index < count; index += prime)
            expected[index] = {CompositeWitnessKind::Divisor, prime};
    }
    return expected;
}
}

Bytes encodeCompactCertifiedGap(const CertifiedGap& proof, const CertifiedGapEncodingLimits& limits)
{
    validateLimits(limits);
    admitHeader(proof.lower, proof.gap, proof.interior.size(), limits);
    admitNodes(proof.lower_certificate, limits);
    admitNodes(proof.upper_certificate, limits);
    const auto expected = DefaultWitnesses(proof.lower, proof.interior.size());
    Writer writer{{}, limits.encoding};
    writer.domain(compact_domain);
    writer.integer(proof.lower);
    writer.integer(proof.gap);
    writeNodes(writer, proof.lower_certificate);
    writeNodes(writer, proof.upper_certificate);
    writer.count(proof.interior.size());
    size_t count = 0;
    for (size_t i = 0; i < expected.size(); ++i)
        count += !SameWitness(expected[i], proof.interior[i]);
    writer.count(count);
    uint64_t previous = 0;
    for (size_t i = 0; i < expected.size(); ++i) {
        const auto& literal = proof.interior[i];
        if (SameWitness(expected[i], literal)) continue;
        encodingRequire(knownKind(literal.kind), "Invalid compact witness kind");
        admitInteger(literal.value, limits);
        writer.count(i + 1 - previous);
        writer.byte(static_cast<uint8_t>(literal.kind));
        writer.integer(literal.value);
        previous = i + 1;
    }
    return writer.data;
}

CertifiedGap decodeCompactCertifiedGap(std::span<const uint8_t> bytes, const CertifiedGapEncodingLimits& limits)
{
    validateLimits(limits);
    encodingRequire(bytes.size() <= limits.encoding.max_encoded_bytes, "Compact proof exceeds byte limit");
    Reader reader{bytes, limits.encoding};
    reader.domain(compact_domain);
    auto lower = readInteger(reader, limits);
    auto gap = reader.integer();
    encodingRequire(gap > 0 && gap - 1 <= limits.evidence.max_interior_positions, "Invalid compact gap length");
    const auto expected_count = (gap - 1).convert_to<uint64_t>();
    admitHeader(lower, gap, expected_count, limits);
    auto first = readNodes(reader, limits);
    auto last = readNodes(reader, limits);
    const auto count = reader.count();
    const auto legacy_header_size = reader.position;
    const auto literals = reader.count();
    const auto size_limit = limits.encoding.max_encoded_bytes;
    constexpr size_t default_size = 3;
    encodingRequire(count == expected_count && literals <= count &&
        literals <= (bytes.size() - reader.position) / 4, "Invalid compact witness count");
    encodingRequire(legacy_header_size <= size_limit && count <= (size_limit - legacy_header_size) / default_size,
                    "Expanded proof exceeds the existing byte limit");
    auto expanded_size = legacy_header_size + count * default_size;
    auto witnesses = DefaultWitnesses(lower, count);
    uint64_t index = 0;
    for (uint64_t i = 0; i < literals; ++i) {
        const auto delta = reader.count();
        encodingRequire(delta > 0 && delta <= count - index, "Invalid compact witness offset");
        index += delta;
        const auto literal_start = reader.position;
        const auto kind = static_cast<CompositeWitnessKind>(reader.byte());
        encodingRequire(knownKind(kind), "Invalid compact witness kind");
        CompositeWitness literal{kind, readInteger(reader, limits)};
        encodingRequire(!SameWitness(literal, witnesses[index - 1]), "Redundant compact witness");
        const auto extra_size = reader.position - literal_start - default_size;
        encodingRequire(extra_size <= size_limit - expanded_size, "Expanded witness exceeds the existing byte limit");
        expanded_size += extra_size;
        witnesses[index - 1] = std::move(literal);
    }
    encodingRequire(reader.position == bytes.size(), "Trailing compact proof data");
    return {std::move(lower), std::move(gap), std::move(first), std::move(last), std::move(witnesses)};
}
} // namespace pgn::core
