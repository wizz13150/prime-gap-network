// MIT. The index of a known block on one branch: the object that branch itself holds.
#pragma once

#include <chain.h>

namespace pgn::core {

// A side branch under admission is checked on scoped copies of its block indexes
// (BuildNativeAdmissionParent), and every "is an ancestor of" test in the native rules compares
// objects. The object the block manager returns for a hash is therefore not an ancestor of a side
// parent even when its block is. A block that settled the audit of a Gold claimed after the fork was
// refused (bad-pgn-audit-witness), and two branches that had each audited a Gold of their own never
// joined again (lab, 10 Dec 2026).
// Every native rule that finds a block by its hash and then compares it with the ancestors of a
// parent takes the object from here. Null when the block is not on the branch that ends at `tip`.
inline const CBlockIndex* BranchIndex(const CBlockIndex& tip, const CBlockIndex* known)
{
    if (!known || !known->phashBlock || known->nHeight < 0 || known->nHeight > tip.nHeight) return nullptr;
    const auto* own = tip.GetAncestor(known->nHeight);
    return own && own->phashBlock && own->GetBlockHash() == known->GetBlockHash() ? own : nullptr;
}

} // namespace pgn::core
