#include "certified_gap.h"
#include "fixed_modular.h"

#include <algorithm>
#include <array>

namespace pgn::core {
namespace {
bool admitted(const Integer &n, std::uint32_t bits) {
  return n >= 0 && (n == 0 || boost::multiprecision::msb(n) < bits);
}
bool provesComposite(const Integer &number, const CompositeWitness &witness) {
  if (witness.value < 2 || witness.value >= number)
    return false;
  switch (witness.kind) {
  case CompositeWitnessKind::Divisor:
    return number % witness.value == 0;
  case CompositeWitnessKind::StrongTestFailure:
    return verifyStrongCompositeWitness(number, witness.value);
  }
  return false;
}
// Every witness of a gap below 2^127, on fixed-size words. True only when each
// one holds; otherwise the caller runs the ordinary check, which names the
// first that does not. No verdict depends on which of the two worked.
bool everyInteriorComposite(const Integer &lower,
                            const std::vector<CompositeWitness> &interior) {
  using namespace fixed_modular;
  if (!Fits(lower) || boost::multiprecision::msb(lower) >= 127 ||
      interior.size() > (std::uint64_t{1} << 31))
    return false;
  const Wide first = lower.convert_to<Wide>() + 1;
  // Nearly every divisor is one of the small primes a proof names by default:
  // the rest of the first position is worked out once for each.
  std::array<std::uint32_t, 64> rests;
  rests.fill(64);
  std::vector<std::size_t> base_two;
  base_two.reserve(interior.size() / 4);
  for (std::size_t i = 0; i < interior.size(); ++i) {
    const auto &witness = interior[i];
    const Wide number = first + i;
    const auto &digits = witness.value.backend();
    if (witness.kind == CompositeWitnessKind::Divisor && !digits.sign() &&
        digits.size() == 1 && *digits.limbs() < rests.size() && number > 64) {
      const auto divisor = std::uint32_t(*digits.limbs());
      if (divisor < 2)
        return false;
      if (rests[divisor] == 64)
        rests[divisor] = std::uint32_t(first % divisor);
      if ((rests[divisor] + std::uint32_t(i)) % divisor != 0)
        return false;
      continue;
    }
    if (!Fits(witness.value))
      return false;
    const Wide value = witness.value.convert_to<Wide>();
    if (value < 2 || value >= number)
      return false;
    if (witness.kind == CompositeWitnessKind::Divisor) {
      if (number % value != 0)
        return false;
    } else if (witness.kind != CompositeWitnessKind::StrongTestFailure) {
      return false;
    } else if ((number & 1) == 0) {
      continue;
    } else if (value == 2) {
      base_two.push_back(i);
    } else if (!StrongTestFails(number, value)) {
      return false;
    }
  }
  if (base_two.size() > 16) {
    const auto fails = CertainBaseTwoFailures(first, interior.size());
    std::erase_if(base_two, [&](std::size_t i) { return fails[i]; });
  }
  constexpr std::size_t lanes = 4;
  std::array<Wide, lanes> twos;
  twos.fill(2);
  std::size_t at = 0;
  for (; at + lanes <= base_two.size(); at += lanes) {
    std::array<Wide, lanes> numbers;
    for (std::size_t i = 0; i < lanes; ++i)
      numbers[i] = first + base_two[at + i];
    if (Bits(numbers.front() - 1) != Bits(numbers.back() - 1))
      break;
    const auto fails = StrongTestFails<lanes>(numbers, twos);
    if (!std::ranges::all_of(fails, [](bool failed) { return failed; }))
      return false;
  }
  for (; at < base_two.size(); ++at)
    if (!StrongTestFails(first + base_two[at], 2))
      return false;
  return true;
}
} // namespace
CertifiedGapCheck verifyCertifiedGap(const CertifiedGap &evidence,
                                     CertifiedGapLimits limits) {
  if (evidence.lower < 2 || evidence.gap <= 0)
    return {CertifiedGapVerdict::InvalidEvidence, 0};
  const auto bits = limits.endpoint_limits.max_integer_bits;
  if (!bits || !admitted(evidence.lower, bits) || !admitted(evidence.gap, bits))
    return {CertifiedGapVerdict::BudgetExceeded, 0};
  const Integer upper = evidence.lower + evidence.gap;
  if (!admitted(upper, bits) ||
      evidence.gap - 1 > limits.max_interior_positions)
    return {CertifiedGapVerdict::BudgetExceeded, 0};
  if (evidence.gap - 1 != evidence.interior.size())
    return {CertifiedGapVerdict::InvalidEvidence, 0};
  for (const auto &witness : evidence.interior) {
    if (witness.kind != CompositeWitnessKind::Divisor &&
        witness.kind != CompositeWitnessKind::StrongTestFailure)
      return {CertifiedGapVerdict::InvalidEvidence, 0};
    // The common case, one word: the two checks below hold.
    const auto &digits = witness.value.backend();
    if (bits >= 64 && !digits.sign() && digits.size() == 1 &&
        *digits.limbs() >= 2)
      continue;
    if (witness.value < 2)
      return {CertifiedGapVerdict::InvalidEvidence, 0};
    if (!admitted(witness.value, bits))
      return {CertifiedGapVerdict::BudgetExceeded, 0};
  }
  for (const auto *certificate :
       {&evidence.lower_certificate, &evidence.upper_certificate}) {
    const auto &expected =
        certificate == &evidence.lower_certificate ? evidence.lower : upper;
    const auto verdict =
        verifyPrimeCertificate(expected, *certificate, limits.endpoint_limits);
    if (verdict == CertificateVerdict::BudgetExceeded)
      return {CertifiedGapVerdict::BudgetExceeded, 0};
    if (verdict != CertificateVerdict::VerifiedPrime)
      return {CertifiedGapVerdict::InvalidEvidence, 0};
  }
  if (everyInteriorComposite(evidence.lower, evidence.interior))
    return {CertifiedGapVerdict::VerifiedConsecutiveGap,
            static_cast<std::uint64_t>(evidence.interior.size())};
  for (std::size_t index = 0; index < evidence.interior.size(); ++index)
    if (!provesComposite(evidence.lower + Integer(index) + 1,
                         evidence.interior[index]))
      return {CertifiedGapVerdict::InvalidEvidence,
              static_cast<std::uint64_t>(index) + 1};
  return {CertifiedGapVerdict::VerifiedConsecutiveGap,
          static_cast<std::uint64_t>(evidence.interior.size())};
}
} // namespace pgn::core
