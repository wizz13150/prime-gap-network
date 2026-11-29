#pragma once

#include <pgn/script_work_proof.h>
#include <hash.h>
#include <algorithm>
#include <array>

namespace pgn::core {

struct GoldTicketAssignment {
    uint256 request;
    uint64_t range{};
    uint64_t deadline{};
    CScript wallet;
    CScript issuer;
    std::array<unsigned char, 16> generation{};
};

inline ScriptWorkContext GoldTicketAssignmentContext(const uint256& chain, const uint256& anchor,
                                                       const GoldTicketAssignment& ticket)
{
    auto hash = TaggedHash("PGN/GOLD/TICKET-ASSIGNMENT/1");
    hash << ticket.request << ticket.range << ticket.deadline << ticket.wallet << ticket.generation;
    return {chain, hash.GetHash(), anchor};
}

inline bool VerifyGoldTicketAssignment(const uint256& chain, const uint256& anchor, uint64_t range_domain_end,
    std::span<const CScript> accepted_issuers, const GoldTicketAssignment& ticket,
    std::span<const unsigned char> proof, ScriptWorkBudget budget)
{
    if (ticket.request.IsNull() || ticket.range >= range_domain_end || !ticket.deadline ||
        ticket.wallet.empty() || ticket.wallet.IsUnspendable() || ticket.wallet.size() > budget.script_bytes ||
        std::ranges::all_of(ticket.generation, [](unsigned char value){ return value == 0; }) ||
        std::ranges::find(accepted_issuers, ticket.issuer) == accepted_issuers.end()) return false;
    return VerifyScriptWork(GoldTicketAssignmentContext(chain, anchor, ticket), ticket.issuer, proof, budget).proof.has_value();
}

} // namespace pgn::core
