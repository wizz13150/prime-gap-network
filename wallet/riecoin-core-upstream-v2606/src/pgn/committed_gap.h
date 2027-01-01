#pragma once
#include "certified_gap.h"
#include "certified_gap_encoding.h"
#include "merit_arithmetic.h"

#include <optional>
#include <utility>

namespace pgn::core {
struct CommittedGapEvidence {
  SegmentResult segment;
  SegmentProof inclusion;
  std::uint64_t record_index;
  CertifiedGap scientific;
};
struct CommittedGapPolicy {
  EncodingLimits encoding;
  CertifiedGapLimits scientific;
  ArithmeticLimits arithmetic;
  LogAccuracy accuracy;
  Integer target_numerator;
  Integer target_denominator;
};
enum class CommittedGapVerdict {
  VerifiedEvidenceAtTarget,
  InvalidCommitment,
  InvalidGapEvidence,
  BelowTarget,
  IndeterminateMerit,
  BudgetExceeded,
  InvalidPolicy,
  InvalidEncoding
};
struct CommittedGapCheck {
  CommittedGapVerdict verdict;
  std::uint64_t interior_positions_examined;
};
CommittedGapCheck verifyCertifiedGapAtTarget(const CertifiedGap&,const CommittedGapPolicy&);
// A gap whose certificate has been checked, with the logarithm of its lower
// prime. Made by CheckGap only; it says nothing of a report or of a target.
class CheckedGap {
  Integer m_lower, m_gap;
  LogBounds m_log;
  CheckedGap(Integer lower, Integer gap, LogBounds log)
      : m_lower(std::move(lower)), m_gap(std::move(gap)), m_log(std::move(log)) {}
  friend std::optional<CheckedGap> CheckGap(const CertifiedGap &,
                                            const CertifiedGapLimits &,
                                            const LogAccuracy &,
                                            const ArithmeticLimits &);

public:
  const Integer &Lower() const { return m_lower; }
  const Integer &Gap() const { return m_gap; }
  const LogBounds &Log() const { return m_log; }
};
// Empty: not a certified gap within these limits. Throws invalid_argument for
// arithmetic limits that admit no logarithm.
std::optional<CheckedGap> CheckGap(const CertifiedGap &,
                                   const CertifiedGapLimits &,
                                   const LogAccuracy &,
                                   const ArithmeticLimits &);
// What is left to judge of a checked gap. The caller checked it within the very
// limits of this policy.
CommittedGapCheck verifyCheckedGapAtTarget(const CheckedGap &,
                                           const CommittedGapPolicy &);
// Candidate composition, NOT chain admission. Caller must obtain the actual
// ticket/range, committed report root and explicit policy from trusted chain
// state. This does not establish ticket eligibility, report completeness,
// coverage, declared merit_class validity, reward, difficulty or fork weight.
CommittedGapCheck verifyCommittedGap(const RangeContract &,
                                     const Digest &expected_report_root,
                                     const CommittedGapEvidence &,
                                     const CommittedGapPolicy &,
                                     const Hasher &);
struct EncodedCommittedGapEvidence {
  Bytes segment_bytes;
  SegmentProof inclusion;
  std::uint64_t record_index;
  Bytes scientific_bytes;
};
CommittedGapCheck verifyCommittedCheckedGap(const RangeContract &,
                                            const Digest &expected_report_root,
                                            const SegmentResult &,
                                            const SegmentProof &,
                                            std::uint64_t record_index,
                                            const CheckedGap &,
                                            const CommittedGapPolicy &,
                                            const Hasher &);
// First peer/disk-byte boundary. Report and scientific proof have separately
// explicit encoding budgets. Canonical parsing then invokes the same scientific
// and merit verifier; no parse-only or trusted-sender acceptance path exists.
CommittedGapCheck verifyEncodedCommittedGap(
    const RangeContract &, const Digest &expected_report_root,
    const EncodedCommittedGapEvidence &, const CommittedGapPolicy &,
    const EncodingLimits &proof_encoding, const Hasher &);
} // namespace pgn::core
