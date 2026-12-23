// MIT. Candidate genesis-committed definition, NOT adopted mainnet policy.
#pragma once
#include <pgn/request_history_archive.h>
#include <pgn/sparse_range_pool.h>
#include <string_view>
namespace pgn::core {
inline constexpr std::string_view RangePolicyEnvelopeTag{"PGNRANGE-POLICY-UNAPPROVED-1"};
struct RangePoolDefinition {
    Integer origin,width,slots;uint32_t seed_delay,lease_blocks;
    uint32_t selection_window{};
    std::optional<Integer> limit{};
    // Where the search continues after a move (GoldChainRules::ticket_move_from). Never encoded: the genesis payload
    // and its identity do not change. ReadChainRangePolicy fills both from the rules of the chain. 0: no move.
    uint64_t move_from{0};
    uint64_t move_back{0};
};
// The first integer a ticket of this chain can cover: the genesis origin, or where the moved search starts.
// Ticket number 1 starts there, so a number always gives a place: start = grid origin + (number - 1) x width.
inline Integer TicketGridOrigin(const RangePoolDefinition& domain)
{
    return domain.move_from ? Integer{domain.origin - domain.width * domain.move_back} : domain.origin;
}
// Where the range `range` of the chain starts. Ranges below move_from keep their place for ever, at every height.
inline Integer TicketRangeStart(const RangePoolDefinition& domain, uint64_t range)
{
    if (domain.move_from && range >= domain.move_from)
        return TicketGridOrigin(domain) + domain.width * (range - domain.move_from);
    return domain.origin + domain.width * range;
}
struct RangePolicyReadBudget {
    uint32_t maximum_outputs,maximum_integer_bytes;
    uint64_t maximum_script_bytes,maximum_payload_bytes;
};
// Candidate encoder for a zero-valued genesis output. Does not create a
// genesis, approve parameters, initialize a node or grant chain authority.
// Pure payload validation only, never a native admission/configuration seal.
std::optional<RangePoolDefinition> DecodeCandidateRangePoolDefinitionPayload(const Bytes&,RangePolicyReadBudget);
std::optional<CScript> BuildCandidateRangePolicyEnvelope(const RangePoolDefinition&,RangePolicyReadBudget);
enum class ChainRangePolicyVerdict {Confirmed,MissingHistory,MissingConfiguration,InvalidParent,
    InvalidConfiguration,DuplicateConfiguration,BudgetExceeded};
struct ChainRangePolicyCheck;
class ChainRangePolicy {
    uint256 m_chain,m_genesis,m_id;RangePoolDefinition m_definition;
    ChainRangePolicy(uint256 chain,uint256 genesis,uint256 id,RangePoolDefinition definition)
        :m_chain(chain),m_genesis(genesis),m_id(id),m_definition(std::move(definition)){}
    friend ChainRangePolicyCheck ReadChainRangePolicy(const CCoinsView&,const CBlockIndex&,
        const NativeRequestHistoryArchive&,RequestHistoryArchiveBudget,RangePolicyReadBudget);
public:
    // Copy semantics preserve the complete immutable definition. No default
    // constructor and no moved-from empty specification retaining a seal.
    ChainRangePolicy(const ChainRangePolicy&)=default;
    ChainRangePolicy& operator=(const ChainRangePolicy&)=default;
    const uint256& Chain()const{return m_chain;}
    const uint256& Genesis()const{return m_genesis;}
    const uint256& Id()const{return m_id;}
    const RangePoolDefinition& Definition()const{return m_definition;}
};
struct ChainRangePolicyCheck {ChainRangePolicyVerdict verdict;std::optional<ChainRangePolicy> policy;};
struct GenesisPolicyPayloadRead {
    ChainRangePolicyVerdict verdict;std::optional<VerifiedNativeRequestBlock> genesis;Bytes payload;
};
// Shared full-coinbase/native-proof/canonical-push gate. Public DTO is NOT a
// sealed configuration; semantic factories call this reader internally.
GenesisPolicyPayloadRead ReadCandidateGenesisPolicyPayload(const CCoinsView&,const CBlockIndex&,
    const NativeRequestHistoryArchive&,RequestHistoryArchiveBudget,RangePolicyReadBudget,std::string_view tag);
// cs_main held. Reads the WHOLE authenticated genesis coinbase from actual
// current ancestry. Exactly one canonical zero-value candidate configuration.
// Absence never imports an upstream/Riecoin default or caller pool definition.
// Authentication is to THIS native chain, not human approval or network launch.
ChainRangePolicyCheck ReadChainRangePolicy(const CCoinsView&,const CBlockIndex&,
    const NativeRequestHistoryArchive&,RequestHistoryArchiveBudget,RangePolicyReadBudget);
bool ChainRangePolicyOnBranch(const CCoinsView&,const CBlockIndex&,const ChainRangePolicy&);
}
