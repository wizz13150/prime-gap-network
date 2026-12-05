#pragma once

#include <pgn/native_work_duty_admission.h>

namespace pgn::core::audit_opening_candidate {

// Evaluate the proposed rule only on an explicitly pinned private epoch.
// The typed proposal comes from the unchanged native request verifier.
inline bool VerifyTicketAdmissionWithoutAuditCredits(const CCoinsView& view, const CBlockIndex& parent,
    const VerifiedProposedTicketRequests& proposal, const NativeWorkDutyActivation& epoch)
{
    const auto height = int64_t(parent.nHeight) + 1;
    return height >= epoch.height &&
           NativeWorkDutyActivationOnBranch(view, parent, epoch) &&
           proposal.Chain() == epoch.chain &&
           proposal.Parent() == parent.GetBlockHash() &&
           proposal.Height() == height;
}

} // namespace pgn::core::audit_opening_candidate
