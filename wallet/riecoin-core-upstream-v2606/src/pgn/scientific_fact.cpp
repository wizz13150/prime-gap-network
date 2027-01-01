// MIT. Native UTXO authorization + exact proof + global mathematical identity.
#include <pgn/certified_gap_memory.h>
#include <pgn/scientific_fact.h>
#include <pgn/canonical_encoding.h>
#include <chain.h>
#include <coins.h>
#include <crypto/sha256.h>
#include <hash.h>
#include <algorithm>
#include <bit>

namespace pgn::core {
namespace {
Digest Sha(std::span<const uint8_t> bytes) {
    Digest result;CSHA256().Write(bytes.data(),bytes.size()).Finalize(result.data());return result;
}
void Limits(detail::Writer& w,const EncodingLimits& l) {
    w.little(l.max_records,8);w.little(l.max_encoded_bytes,8);
    w.little(l.max_integer_bytes,4);w.little(l.max_segments,4);
}
bool CurrentOwner(const CCoinsView& view,const UtxoOwnerContext& c,const CScript& script) {
    if(view.GetBestBlock()!=c.expected_tip)return false;
    const auto coin=view.GetCoin(c.owner_coin);return coin&&!coin->IsSpent()&&coin->out.scriptPubKey==script;
}
} // namespace

uint256 ScientificGapFactKey(const Integer& lower,const Integer& gap,const EncodingLimits& limits) {
    detail::Writer w{{},limits};w.domain("PGN/UNAPPROVED/GLOBAL-GAP-FACT/1");
    w.integer(lower);w.integer(gap);
    const auto digest=Sha(w.data);uint256 result;std::copy(digest.begin(),digest.end(),result.begin());return result;
}

namespace {
void PutMembershipInteger(Bytes& bytes,const Integer& value) {
    detail::encodingRequire(value>=0&&(value==0||boost::multiprecision::msb(value)<256),"Gold membership integer exceeds its encoding");
    for(int i=31;i>=0;--i)bytes.push_back(((value>>(i*8))&255).convert_to<uint8_t>());
}
bool CheckGoldCandidateMembership(const ScientificFactContext& context,const Integer& lower,const Integer& gap,
        const GoldCandidateMembership& membership) {
    auto count=membership.count,index=membership.index;
    if(index>=count||Integer{count}>context.range.length||membership.siblings.size()>64)return false;
    std::array<bool,64> right_path{};
    size_t depth=0;
    while(count>1){
        const auto split=std::bit_floor(count-1);
        const bool right=index>=split;
        right_path[depth++]=right;
        if(right){index-=split;count-=split;}
        else count=split;
    }
    if(depth!=membership.siblings.size())return false;
    Bytes leaf{0};
    PutMembershipInteger(leaf,lower);
    PutMembershipInteger(leaf,gap);
    auto digest=Sha(leaf);
    std::array<uint8_t,65> branch{};
    branch[0]=1;
    for(const auto& sibling:membership.siblings){
        const bool right=right_path[--depth];
        const auto& left_hash=right?sibling:digest;
        const auto& right_hash=right?digest:sibling;
        std::copy(left_hash.begin(),left_hash.end(),branch.begin()+1);
        std::copy(right_hash.begin(),right_hash.end(),branch.begin()+33);
        digest=Sha(branch);
    }
    detail::Writer out{{},context.policy.encoding};
    out.domain("PGN/GOLD-CANDIDATE-MEMBERSHIP/1");
    out.raw(context.range.ticket_id);
    Bytes bounds;
    PutMembershipInteger(bounds,context.range.start);
    PutMembershipInteger(bounds,context.range.start+context.range.length);
    for(int i=7;i>=0;--i)bounds.push_back(uint8_t(membership.count>>(i*8)));
    out.raw(bounds);
    out.raw(digest);
    if(std::ranges::all_of(membership.legacy_root,[](uint8_t value){return value==0;}))return false;
    return CombinedGoldScientificRoot(membership.legacy_root,Sha(out.data))==context.report_root;
}
struct CheckedEvidence {ScientificFactVerdict verdict;std::optional<CommittedGapVerdict> evidence;std::optional<uint256> key;};
CheckedEvidence CheckEvidence(const ScientificFactContext& context,const EncodedCommittedGapEvidence& encoded){
    try{
        auto segment=decodeSegment(context.range,encoded.segment_bytes,context.policy.encoding);
        auto science=decodeCertifiedGap(encoded.scientific_bytes,{context.proof_encoding,context.policy.scientific});
        const auto key=ScientificGapFactKey(science.lower,science.gap,context.policy.encoding);
        const auto check=verifyCommittedGap(context.range,context.report_root,
            {std::move(segment),encoded.inclusion,encoded.record_index,std::move(science)},context.policy,Sha);
        if(check.verdict!=CommittedGapVerdict::VerifiedEvidenceAtTarget)return {ScientificFactVerdict::InvalidEvidence,check.verdict,{}};
        if(key.IsNull())return {ScientificFactVerdict::InvalidContext,check.verdict,{}};
        return {ScientificFactVerdict::Verified,check.verdict,key};
    }catch(const std::invalid_argument&){return {ScientificFactVerdict::InvalidEvidence,CommittedGapVerdict::InvalidEncoding,{}};}
}
}
Digest CombinedGoldScientificRoot(const Digest& legacy,const Digest& membership){
    detail::Writer out{{},{0,128,0,0}};
    out.domain("PGN/GOLD-SCIENTIFIC-ROOT/2");
    out.raw(legacy);
    out.raw(membership);
    return Sha(out.data);
}
std::optional<uint256> ScientificWorkIdentity(const ScientificFactContext& c) {
    try {
        if(c.chain.IsNull()||c.range.start<0||c.range.length<=0||!c.range.segments)return {};
        detail::Writer w{{},c.policy.encoding};w.domain("PGN/UNAPPROVED/SCIENTIFIC-WORK/1");
        w.raw(c.chain);w.raw(c.range.ticket_id);w.integer(c.range.start);w.integer(c.range.length);w.little(c.range.segments,4);w.raw(c.report_root);
        Limits(w,c.policy.encoding);Limits(w,c.proof_encoding);
        const auto& s=c.policy.scientific;w.little(s.endpoint_limits.max_integer_bits,4);w.little(s.endpoint_limits.max_nodes,4);w.little(s.endpoint_limits.max_factors_per_node,4);w.little(s.max_interior_positions,8);
        const auto& a=c.policy.arithmetic;w.little(a.max_input_bits,4);w.little(a.max_fractional_bits,4);w.little(a.max_series_terms,4);
        w.little(c.policy.accuracy.fractional_bits,4);w.little(c.policy.accuracy.series_terms,4);
        w.integer(c.policy.target_numerator);w.integer(c.policy.target_denominator);
        const auto digest=Sha(w.data);uint256 result;std::copy(digest.begin(),digest.end(),result.begin());
        return result.IsNull()?std::nullopt:std::optional{result};
    } catch(const std::invalid_argument&) { return {}; }
}
std::optional<uint256> AuditedGoldWorkIdentity(const ScientificFactContext& context,const Integer& lower,const Integer& gap){
    const auto bound_work=ScientificWorkIdentity(context);
    if(!bound_work||lower<context.range.start||lower>=context.range.start+context.range.length||gap<=0)return {};
    try {
        detail::Writer w{{},context.policy.encoding};w.domain("PGN/AUDITED-GOLD-WORK/1");
        w.raw(*bound_work);w.integer(lower);w.integer(gap);
        const uint256 work{Sha(w.data)};
        return work.IsNull()?std::nullopt:std::optional{work};
    }catch(const std::invalid_argument&){return {};}
}
ScientificFactCheck VerifyScientificFact(const CCoinsView& view,const UtxoOwnerAuthorization& owner,
    const ScientificFactContext& context,const EncodedCommittedGapEvidence& encoded) {
    const auto work=ScientificWorkIdentity(context);
    if(!work)return {ScientificFactVerdict::InvalidContext,{},{}};
    if(owner.Context().chain!=context.chain||owner.Context().work!=*work)return {ScientificFactVerdict::OwnerMismatch,{},{}};
    if(!CurrentOwner(view,owner.Context(),owner.Script()))return {ScientificFactVerdict::StaleOwner,{},{}};
    const auto checked=CheckEvidence(context,encoded);
    if(!checked.key)return {checked.verdict,checked.evidence,{}};
    if(!CurrentOwner(view,owner.Context(),owner.Script()))return {ScientificFactVerdict::StaleOwner,checked.evidence,{}};
    return {ScientificFactVerdict::Verified,checked.evidence,VerifiedScientificFact{*checked.key,owner}};
}
ScientificEvidenceCheck VerifyScientificEvidence(const ScientificFactContext& context,const EncodedCommittedGapEvidence& encoded){
    const auto work=ScientificWorkIdentity(context);
    if(!work)return {ScientificFactVerdict::InvalidContext,{},{}};
    const auto checked=CheckEvidence(context,encoded);
    if(!checked.key)return {checked.verdict,checked.evidence,{}};
    return {ScientificFactVerdict::Verified,checked.evidence,VerifiedScientificEvidence{context.chain,*work,*checked.key}};
}
ScientificEvidenceCheck VerifyScientificEvidence(const ScientificFactContext& context,const EncodedCommittedGapEvidence& encoded,
    const CheckedGap& gap){
    const auto work=ScientificWorkIdentity(context);
    if(!work)return {ScientificFactVerdict::InvalidContext,{},{}};
    try{
        const auto segment=decodeSegment(context.range,encoded.segment_bytes,context.policy.encoding);
        const auto key=ScientificGapFactKey(gap.Lower(),gap.Gap(),context.policy.encoding);
        const auto check=verifyCommittedCheckedGap(context.range,context.report_root,segment,encoded.inclusion,
            encoded.record_index,gap,context.policy,Sha);
        if(check.verdict!=CommittedGapVerdict::VerifiedEvidenceAtTarget)
            return {ScientificFactVerdict::InvalidEvidence,check.verdict,{}};
        if(key.IsNull())return {ScientificFactVerdict::InvalidContext,check.verdict,{}};
        return {ScientificFactVerdict::Verified,check.verdict,VerifiedScientificEvidence{context.chain,*work,key}};
    }catch(const std::invalid_argument&){
        return {ScientificFactVerdict::InvalidEvidence,CommittedGapVerdict::InvalidEncoding,{}};
    }
}
std::optional<uint256> ScientificEvidenceKey(const ScientificFactContext& context,const EncodedCommittedGapEvidence& encoded,
    const CheckedGap& gap){
    try{
        const auto segment=decodeSegment(context.range,encoded.segment_bytes,context.policy.encoding);
        const auto key=ScientificGapFactKey(gap.Lower(),gap.Gap(),context.policy.encoding);
        const auto check=verifyCommittedCheckedGap(context.range,context.report_root,segment,encoded.inclusion,
            encoded.record_index,gap,context.policy,Sha);
        if(check.verdict!=CommittedGapVerdict::VerifiedEvidenceAtTarget||key.IsNull())return {};
        return key;
    }catch(const std::invalid_argument&){return {};}
}
ScientificEvidenceCheck VerifyAuditedLegacyGoldEvidence(const ScientificFactContext& context,
    const EncodedCommittedGapEvidence& encoded){
    const auto checked=CheckEvidence(context,encoded);
    if(!checked.key)return {checked.verdict,checked.evidence,{}};
    try {
        const auto gap=decodeCertifiedGap(encoded.scientific_bytes,{context.proof_encoding,context.policy.scientific});
        const auto work=AuditedGoldWorkIdentity(context,gap.lower,gap.gap);
        if(!work)return {ScientificFactVerdict::InvalidContext,checked.evidence,{}};
        return {ScientificFactVerdict::Verified,checked.evidence,
            VerifiedScientificEvidence{context.chain,*work,*checked.key}};
    }catch(const std::invalid_argument&){
        return {ScientificFactVerdict::InvalidEvidence,CommittedGapVerdict::InvalidEncoding,{}};
    }
}
ScientificEvidenceCheck VerifyAuditedGoldEvidence(const ScientificFactContext& context,std::span<const uint8_t> bytes,
    const GoldCandidateMembership& membership){
    try {
        if(const auto gap=CertifiedGapMemory::Instance().Check(bytes,EvidenceName::OfCertificate(bytes),
                {context.proof_encoding,context.policy.scientific,context.policy.accuracy,context.policy.arithmetic})){
            // The same questions in the same order as below, without the mathematics of the certificate.
            const auto work=AuditedGoldWorkIdentity(context,gap->Lower(),gap->Gap());
            if(!work)return {ScientificFactVerdict::InvalidContext,{},{}};
            if(!CheckGoldCandidateMembership(context,gap->Lower(),gap->Gap(),membership))
                return {ScientificFactVerdict::InvalidEvidence,CommittedGapVerdict::InvalidCommitment,{}};
            const auto result=verifyCheckedGapAtTarget(*gap,context.policy);
            if(result.verdict!=CommittedGapVerdict::VerifiedEvidenceAtTarget)
                return {ScientificFactVerdict::InvalidEvidence,result.verdict,{}};
            const auto key=ScientificGapFactKey(gap->Lower(),gap->Gap(),context.policy.encoding);
            if(key.IsNull())return {ScientificFactVerdict::InvalidContext,result.verdict,{}};
            return {ScientificFactVerdict::Verified,result.verdict,VerifiedScientificEvidence{context.chain,*work,key}};
        }
        // Refused: say why, as always.
        const auto gap=decodeCertifiedGap(bytes,{context.proof_encoding,context.policy.scientific});
        const auto work=AuditedGoldWorkIdentity(context,gap.lower,gap.gap);
        if(!work)return {ScientificFactVerdict::InvalidContext,{},{}};
        if(!CheckGoldCandidateMembership(context,gap.lower,gap.gap,membership))
            return {ScientificFactVerdict::InvalidEvidence,CommittedGapVerdict::InvalidCommitment,{}};
        const auto result=verifyCertifiedGapAtTarget(gap,context.policy);
        if(result.verdict!=CommittedGapVerdict::VerifiedEvidenceAtTarget)
            return {ScientificFactVerdict::InvalidEvidence,result.verdict,{}};
        const auto key=ScientificGapFactKey(gap.lower,gap.gap,context.policy.encoding);
        if(key.IsNull())return {ScientificFactVerdict::InvalidContext,result.verdict,{}};
        return {ScientificFactVerdict::Verified,result.verdict,VerifiedScientificEvidence{context.chain,*work,key}};
    }catch(const std::invalid_argument&){
        return {ScientificFactVerdict::InvalidEvidence,CommittedGapVerdict::InvalidEncoding,{}};
    }
}
ScriptScientificCheck BindScientificEvidenceToScript(const uint256& expectedParent,const VerifiedScriptWork& owner,
    const VerifiedScientificEvidence& science){
    if(expectedParent.IsNull())return {ScientificFactVerdict::InvalidContext,{},{}};
    if(owner.Context().chain!=science.Chain()||owner.Context().work!=science.Work()||owner.Context().parent!=expectedParent)
        return {ScientificFactVerdict::OwnerMismatch,{},{}};
    return {ScientificFactVerdict::Verified,CommittedGapVerdict::VerifiedEvidenceAtTarget,VerifiedScriptScientificCandidate{science,owner}};
}
ScriptScientificCheck VerifyScriptScientificCandidate(const uint256& expectedParent,const VerifiedScriptWork& owner,
    const ScientificFactContext& context,const EncodedCommittedGapEvidence& encoded){
    const auto work=ScientificWorkIdentity(context);
    if(!work||expectedParent.IsNull())return {ScientificFactVerdict::InvalidContext,{},{}};
    if(owner.Context().chain!=context.chain||owner.Context().work!=*work||owner.Context().parent!=expectedParent)
        return {ScientificFactVerdict::OwnerMismatch,{},{}};
    const auto checked=CheckEvidence(context,encoded);
    if(!checked.key)return {checked.verdict,checked.evidence,{}};
    return BindScientificEvidenceToScript(expectedParent,owner,VerifiedScientificEvidence{context.chain,*work,*checked.key});
}
ScientificParentVerdict InspectScientificCandidateParent(const CCoinsView& parent,const VerifiedScriptScientificCandidate& candidate){
    const auto head=parent.GetPgnFactHead();
    if(!head)return ScientificParentVerdict::Unenrolled;
    const auto tip=parent.GetBestBlock();
    if(head->tip!=tip||candidate.OwnerProof().Context().parent!=tip)return ScientificParentVerdict::StaleParent;
    if(head->chain!=candidate.Science().Chain())return ScientificParentVerdict::WrongChain;
    if(parent.GetPgnFact(candidate.Key()))return ScientificParentVerdict::AlreadyClaimed;
    return ScientificParentVerdict::UnclaimedAtParent;
}
FactHistoryStep PrepareScientificFactForward(const CCoinsView& parent,const CBlockIndex& index,
    std::span<const VerifiedScientificFact> facts) {
    const auto head=parent.GetPgnFactHead();
    if(!head||!index.phashBlock||!index.pprev||!index.pprev->phashBlock||
        head->tip!=parent.GetBestBlock()||index.pprev->GetBlockHash()!=head->tip||index.GetBlockHash()==head->tip)
        throw std::logic_error("Scientific forward requires exact enrolled native parent");
    FactCommit forward{head,FactHead{head->chain,index.GetBlockHash()},{}};
    for(const auto& fact:facts){
        if(fact.Owner().chain!=head->chain||fact.Owner().expected_tip!=head->tip||!CurrentOwner(parent,fact.Owner(),fact.OwnerScript()))
            throw std::logic_error("Scientific forward owner/context changed");
        if(parent.GetPgnFact(fact.Key()))throw std::logic_error("Global mathematical fact already claimed");
        forward.changes.push_back({fact.Key(),{},FactClaim{fact.Owner().work,index.GetBlockHash()}});
    }
    std::sort(forward.changes.begin(),forward.changes.end(),[](const auto& a,const auto& b){return a.fact<b.fact;});
    if(!forward.Valid())throw std::logic_error("Scientific forward has duplicate or invalid global facts");
    return {FactDirection::Forward,std::move(forward)};
}
} // namespace pgn::core
