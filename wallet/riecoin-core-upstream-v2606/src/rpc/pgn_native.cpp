#include <pgn/due_payments.h>
#include <pgn/social_identity_snapshot.h>
#include <common/args.h>
#include <core_io.h>
#include <node/context.h>
#include <pgn/native_detached_audit_transcript.h>
#define PGN_PREVIEW_COMPACT_ADMISSION 1
#include <pgn/native_planned_audit_witness.h>
#include <pgn/native_compact_gold_claim.h>
#include <pgn/native_autonomous_admission.h>
#include <pgn/native_gold_rosette_claims.h>
#include <pgn/native_audit_settlement.h>
#include <pgn/gold_testnet_scope.h>
#include <pgn/native_compact_gold_kzg_carrier_preview.h>
#include <pgn/native_gold_lease_authorities.h>
#include <pgn/native_gold_common_window.h>
#include <pgn/native_gold_lease_epoch.h>
#include <pgn/native_compact_gold_early_projection.h>
#include <pgn/native_compact_gold_early_scope.h>
#define PGN_PREVIEW_PLANNED_SETTLEMENT 1
// Copyright (c) 2026 The PGN developers. MIT.
// Native current-state work interface. No search, wallet keys or caller seals.
#include <pgn/native_elapsed_retarget.h>
#include <pgn/native_hourly_activation.h>
#include <pgn/hourly_target_quote.h>
#include <pgn/gold_chain_rules.h>
#include <pgn/native_science_target.h>
#include <pgn/native_node_options.h>
#include <pgn/rpc_audit_cache.h>
#include <pgn/rpc_audit_incremental.h>
#include <pgn/rpc_audit_commitment.h>
#include <pgn/rpc_history_cache.h>
#include <pgn/rpc_public_attribution.h>
#include <pgn/native_network_metrics.h>
#include <pgn/native_leaderboard.h>
#include <pgn/native_leaderboard_profiles.h>
#include <pgn/social.h>
#include <pgn/validated_range_coverage.h>
#include <pgn/leaderboard_gold_records.h>
#include <pgn/leaderboard_kept.h>
#include <pgn/leaderboard_snapshot_cache.h>
#include <pgn/audit_activity_selection.h>
#include <pgn/ticket_atlas_projection.h>
#include <pgn/proposed_ticket_requests.h>
#include <pgn/native_work_duty_admission.h>
#include <pgn/native_science_monetary_plan.h>
#include <pgn/native_early_gold_accepted_history.h>
#include <consensus/consensus.h>
#include <consensus/merkle.h>
#include <consensus/validation.h>
#include <key_io.h>
#include <node/blockstorage.h>
#include <node/miner.h>
#include <node/mining_args.h>
#include <rpc/server.h>
#include <rpc/server_util.h>
#include <rpc/util.h>
#include <util/time.h>
#include <util/strencodings.h>
#include <algorithm>
#include <charconv>
#include <limits>
#include <logging.h>
#include <set>
#include <memory>
#include <mutex>
using namespace pgn::core;
namespace {
void RequireNative(const ChainstateManager& manager){
    if(!manager.GetConsensus().pgn_native_proof||!manager.m_options.pgn_candidate_science_budget||
       !manager.m_options.pgn_candidate_bootstrap_budget)throw JSONRPCError(RPC_MISC_ERROR,"Complete native PGN profile required");
}
struct OwnHistory {const NativeRequestHistoryArchive& archive;std::shared_ptr<const VerifiedRequestRegistry> registry;};
OwnHistory ReadOwnHistory(ChainstateManager& manager){
    AssertLockHeld(cs_main);
    RequireNative(manager);auto& active=manager.ActiveChainstate();const auto& b=manager.m_options.pgn_candidate_science_budget->schedule;
    const auto* parent=manager.ActiveChain().Tip();const auto* archive=active.PgnRequestHistory();
    if(!parent)throw JSONRPCError(RPC_MISC_ERROR,"Own native history unavailable");
    const auto genesis=manager.GetConsensus().hashGenesisBlock;const auto tip=parent->GetBlockHash();
    static RpcHistorySnapshotCache<VerifiedRequestRegistry,uint256> saved;
    const auto head=active.CoinsTip().GetPgnFactHead();
    if(!head||head->chain!=genesis||head->tip!=tip||active.CoinsTip().GetBestBlock()!=tip||!parent->IsValid(BLOCK_VALID_SCRIPTS)){
        saved.reset();throw JSONRPCError(RPC_MISC_ERROR,"Own native history does not match current parent");
    }
    if(auto hit=saved.get(&active,tip,genesis);archive&&hit&&hit->Size()<=b.maximum_requests)return {*archive,std::move(hit)};
    saved.reset(); // Release the prior branch before building another snapshot.
    std::optional<VerifiedRequestRegistry> registry;
    auto replay=active.ReplayPgnRequestHistory(registry,{b.maximum_blocks,b.maximum_requests,b.archive,b.scan});
    while(replay.verdict==RequestReplayVerdict::MoreWork&&replay.blocks)
        replay=active.ReplayPgnRequestHistory(registry,{b.maximum_blocks,b.maximum_requests,b.archive,b.scan});
    archive=active.PgnRequestHistory(); // Cold replay may have opened the archive.
    if(replay.verdict!=RequestReplayVerdict::AtParent||!registry||!archive)
        throw JSONRPCError(RPC_MISC_ERROR,"Own native history unavailable or local reconstruction capacity reached");
    auto snapshot=std::make_shared<const VerifiedRequestRegistry>(std::move(*registry));
    saved.retain(&active,tip,genesis,snapshot);
    return {*archive,std::move(snapshot)};
}
CBlockIndex& Tip(ChainstateManager& manager){auto* tip=manager.ActiveChain().Tip();if(!tip)throw JSONRPCError(RPC_IN_WARMUP,"Native chain tip unavailable");return *tip;}
// The header time of a block built now on this tip: the hour every rule of that block is read at.
int64_t NextHeaderTime(const CBlockIndex& tip){return std::max<int64_t>(GetTime(),tip.GetMedianTimePast()+1);}
std::string HexBlock(const CBlock& block){DataStream bytes;bytes<<TX_WITH_WITNESS(block);return HexStr(std::span<const unsigned char>{reinterpret_cast<const unsigned char*>(bytes.data()),bytes.size()});}
std::string HexHeader(const CBlock& block){DataStream bytes;bytes<<static_cast<const CBlockHeader&>(block);return HexStr(std::span<const unsigned char>{reinterpret_cast<const unsigned char*>(bytes.data()),bytes.size()});}
std::shared_ptr<const NativeAuditLedger> ReadRpcAuditLedger(ChainstateManager& manager,const OwnHistory& history,const CBlockIndex& tip){
 AssertLockHeld(cs_main);
 static RpcAuditSnapshotCache<NativeAuditLedger,uint256> saved;
 auto& active=manager.ActiveChainstate();const auto genesis=manager.GetConsensus().hashGenesisBlock;
 if(auto hit=saved.get(&active,tip.GetBlockHash(),genesis))return hit;
 const auto& budget=*manager.m_options.pgn_candidate_science_budget;
 const bool private_receipts=NativeArchiveFreeGold(genesis);
 if(tip.pprev){
  auto snapshot=saved.advance(&active,tip.pprev->GetBlockHash(),tip.GetBlockHash(),genesis,
   [&](const std::shared_ptr<const NativeAuditLedger>& previous)->std::shared_ptr<const NativeAuditLedger>{
    if(!private_receipts)
      return AdvanceRpcAuditLedger(previous,active.CoinsTip(),tip,history.archive,budget.policy,budget.schedule,budget.signature);
    auto projection=std::make_shared<NativeAuditLedger>(*previous);
    if(!AppendAcceptedEarlyGoldAudits(manager,active.CoinsTip(),history.archive,tip,tip.nHeight,tip.nHeight,*projection))return {};
    return projection;
   });
  if(snapshot){LogDebug(BCLog::RPC,"PGN RPC audit snapshot direct-child %s\n",tip.GetBlockHash().GetHex());return snapshot;}
 }
 saved.reset(); // Release the old retained ledger before rebuilding another tip.
 auto ledger=ReadNativeAuditLedger(active.CoinsTip(),tip,history.archive,budget.policy,budget.schedule,budget.signature,
     ReplayCacheStorage::MemoryOnly);
 if(!ledger)return {};
 if(private_receipts && tip.nHeight>0 && !AppendAcceptedEarlyGoldAudits(manager,active.CoinsTip(),history.archive,tip,1,tip.nHeight,*ledger))return {};
 auto snapshot=std::make_shared<const NativeAuditLedger>(std::move(*ledger));
 // Retain one immutable snapshot by charge budget, not an unrelated row
 // cutoff. Variable allocated capacities (including signatures) are charged.
 saved.retain(&active,tip.GetBlockHash(),genesis,snapshot);

 return snapshot;
}
// What the chain owed on the parent of a block of the active chain, and this block paid (pgn/due_payments.h).
std::optional<DuePayments> PaidWithoutClaim(ChainstateManager& manager,const CBlockIndex& block)
{
 AssertLockHeld(cs_main);
 if(!block.pprev||!PayableGapsKnown(GoldChainRulesFor(manager.GetConsensus().hashGenesisBlock),block.pprev->GetBlockTime()))return DuePayments{};
 const auto& tip=Tip(manager);const auto& budget=*manager.m_options.pgn_candidate_science_budget;
 const auto& view=manager.ActiveChainstate().CoinsTip();const auto history=ReadOwnHistory(manager);
 const auto ranges=ReadChainRangePolicy(view,tip,history.archive,budget.schedule.archive,budget.policy);
 return ranges.policy?ReadDuePayments(view,*block.pprev,history.archive,budget,*ranges.policy,&tip):std::nullopt;
}
#include <rpc/pgn_leaderboard.inc>
RPCMethod getpgnstate(){
 return RPCMethod{"getpgnstate","Read actual native issuance, target and assigned ranges at the current tip.",{{"offset",RPCArg::Type::NUM,RPCArg::Default{0},"First lease, ordered newest issue height first, then lower range bound"},{"limit",RPCArg::Type::NUM,RPCArg::Default{100},"Page size 1 through 100"},{"request_id",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Exact owned request lookup"}},
 RPCResult{RPCResult::Type::OBJ,"","Native state",{
  {RPCResult::Type::STR_HEX,"genesis","Native genesis"},{RPCResult::Type::NUM,"height","Current height"},
  {RPCResult::Type::NUM,"median_time_past","Median chain time at this exact tip"},
  {RPCResult::Type::STR_HEX,"bestblockhash","Current tip"},{RPCResult::Type::STR,"phase","bootstrap or scientific"},
  {RPCResult::Type::STR,"cap_atomic","Exact lifetime cap"},{RPCResult::Type::STR,"minted_atomic","Exact cumulative issued amount"},
  {RPCResult::Type::STR,"promised_atomic","Exact unissued obligations"},{RPCResult::Type::STR,"near_miss_pool_atomic","Exact near miss pool"},
  {RPCResult::Type::STR,"audit_pool_atomic","Exact audit pool"},{RPCResult::Type::NUM,"merit_target_q16","Next scientific threshold /65536"},
   {RPCResult::Type::STR,"merit_retarget_mode",true,"Active next-block controller; never a local difficulty override"},
   {RPCResult::Type::NUM,"merit_retarget_activation_height",true,"Existing testnet consensus transition height"},
   {RPCResult::Type::NUM,"merit_retarget_half_life_seconds",true,"Elapsed controller response scale"},
   {RPCResult::Type::NUM,"merit_retarget_minimum_q16",true,"Retained-result compatible threshold floor /65536"},
   {RPCResult::Type::NUM,"issuance_snapshot_version","Retained native snapshot format; absence is preserved"},
   {RPCResult::Type::STR,"audit_paid_atomic",true,"Exact cumulative audit reserve paid; present only in v5"},
   {RPCResult::Type::STR_HEX,"audit_activation_contract",true,"Published compiled existing-chain activation contract digest"},
   {RPCResult::Type::NUM,"audit_activation_height",true,"Consensus activation height; does not select a local activation"},
  {RPCResult::Type::NUM,"segments","Report segmentation"},
  {RPCResult::Type::NUM,"ticket_lease_seconds",true,"Lease duration for timed requests created by getpgnticketrequest"},
  {RPCResult::Type::NUM,"self_reservation_seconds",true,"Engine reservation duration. Each reservation carries its own signed deadline"},
  {RPCResult::Type::ARR,"leases","Actual active assignments",{{RPCResult::Type::OBJ,"","Lease",{
   {RPCResult::Type::STR_HEX,"request","Signed request ID"},{RPCResult::Type::STR,"start","Inclusive lower-prime bound"},
   {RPCResult::Type::STR,"end","Exclusive lower-prime bound"},{RPCResult::Type::NUM,"issued","Issue height"},
   {RPCResult::Type::STR,"deadline_clock","ledger_height or median_chain_time"},
   {RPCResult::Type::NUM,"deadline",true,"Legacy computation deadline height"},
   {RPCResult::Type::NUM,"issued_time",true,"Timed computation issue median chain time"},
   {RPCResult::Type::NUM,"deadline_time",true,"Timed computation deadline; submitted reports remain retained"},
   {RPCResult::Type::NUM,"lease_seconds",true,"Signed computation duration"},{RPCResult::Type::STR,"state","Assigned or submitted"},
   {RPCResult::Type::STR_HEX,"report_root",true,"Present after report commitment"},{RPCResult::Type::STR_HEX,"miner_script","Authenticated miner script"},
   {RPCResult::Type::STR_HEX,"reward_script","Authenticated reward script"}}}}}}},RPCExamples{""},
 [](const RPCMethod&,const JSONRPCRequest& request)->UniValue{
  auto& manager=EnsureAnyChainman(request.context);LOCK(cs_main);RequireNative(manager);auto& active=manager.ActiveChainstate();auto& tip=Tip(manager);
  const auto history=ReadOwnHistory(manager);const auto& budget=*manager.m_options.pgn_candidate_science_budget;
  const auto money=active.CoinsTip().GetPgnIssuanceState();if(!money||!money->pools||!money->partition)
    throw JSONRPCError(RPC_MISC_ERROR,"Native monetary state unavailable; no zero fallback");
  const auto range=ReadChainRangePolicy(active.CoinsTip(),tip,history.archive,budget.schedule.archive,budget.policy);
  const auto science=ReadChainSciencePolicy(active.CoinsTip(),tip,history.archive,budget.schedule.archive,budget.policy,
      &budget.schedule,&budget.signature,ReplayCacheStorage::MemoryOnly);
  if(!range.policy||!science.policy)throw JSONRPCError(RPC_MISC_ERROR,"Own native definitions unavailable");
   const auto offset=request.params[0].isNull()?0:request.params[0].getInt<int64_t>(),limit=request.params[1].isNull()?100:request.params[1].getInt<int64_t>();if(offset<0||limit<1||limit>100)throw JSONRPCError(RPC_INVALID_PARAMETER,"Bounded lease page required");
   std::optional<uint256> selected;if(!request.params[2].isNull()){const auto text=request.params[2].get_str();selected=uint256::FromHex(text);if(!selected||selected->IsNull()||selected->GetHex()!=text)throw JSONRPCError(RPC_INVALID_PARAMETER,"Canonical request lookup required");}
   std::vector<CandidateRangeLease> leases_to_show;size_t total_active{};
   if(selected){
    auto found=ReconstructCandidateRangeLease(active.CoinsTip(),tip,*range.policy,history.archive,budget.schedule,*selected);
    if(found.verdict!=RangeScheduleVerdict::ReconstructedCandidate)throw JSONRPCError(RPC_MISC_ERROR,"Complete native range schedule held; no fabricated free ranges");
    total_active=found.active_count;if(found.lease)leases_to_show.push_back(std::move(*found.lease));
   }else{
    auto schedule=ReconstructCandidateRangeSchedule(active.CoinsTip(),tip,*range.policy,history.archive,budget.schedule);
    if(!schedule.schedule)throw JSONRPCError(RPC_MISC_ERROR,"Complete native range schedule held; no fabricated free ranges");
    total_active=schedule.schedule->active.size();leases_to_show=std::move(schedule.schedule->active);
     // Sort the complete presentation copy before pagination. The range
     // schedule and its consensus selection order remain untouched.
     std::sort(leases_to_show.begin(),leases_to_show.end(),[](const CandidateRangeLease& a,const CandidateRangeLease& b){
      if(a.issued!=b.issued)return a.issued>b.issued;
      return a.assignment.start<b.assignment.start;
     });
   }
  const auto phase=InspectNativeBootstrapPhase(active.CoinsTip(),tip,manager.m_options.pgn_candidate_bootstrap_budget->maximum_phase_blocks);
  if(phase!=NativeBootstrapPhaseVerdict::Bootstrap&&phase!=NativeBootstrapPhaseVerdict::Scientific)throw JSONRPCError(RPC_MISC_ERROR,"Native phase history held");
  const auto q=NativeScientificHeaderTarget(*science.policy);
  if(!q)throw JSONRPCError(RPC_MISC_ERROR,"Native target unavailable");
  UniValue result{UniValue::VOBJ};result.pushKV("genesis",manager.GetConsensus().hashGenesisBlock.GetHex());result.pushKV("height",tip.nHeight);
  result.pushKV("bestblockhash",tip.GetBlockHash().GetHex());result.pushKV("median_time_past",tip.GetMedianTimePast());result.pushKV("phase",phase==NativeBootstrapPhaseVerdict::Bootstrap?"bootstrap":"scientific");
  result.pushKV("cap_atomic",std::to_string(money->cap));result.pushKV("minted_atomic",std::to_string(money->minted));result.pushKV("promised_atomic",std::to_string(money->promised));
  result.pushKV("near_miss_pool_atomic",std::to_string(money->pools->near_miss));result.pushKV("audit_pool_atomic",std::to_string(money->pools->audit));
   result.pushKV("issuance_snapshot_version",money->audit_settlement?(money->audit_settlement->grouped?6:5):money->epochs?4:money->pools?3:money->partition?2:1);
   if(money->audit_settlement)result.pushKV("audit_paid_atomic",std::to_string(money->audit_settlement->total_paid));
   if(const auto activation=ConfiguredAuditSettlementActivation(manager.GetConsensus().hashGenesisBlock);activation&&activation->chain==manager.GetConsensus().hashGenesisBlock){
       result.pushKV("audit_activation_contract",activation->Id().GetHex());result.pushKV("audit_activation_height",activation->height);
   }
  if(money->epochs){result.pushKV("gold_blocks",money->epochs->golds);result.pushKV("last_gold_ledger_height",money->epochs->last_gold_height);}else if(phase==NativeBootstrapPhaseVerdict::Bootstrap){result.pushKV("gold_blocks",0);result.pushKV("last_gold_ledger_height",0);}else throw JSONRPCError(RPC_MISC_ERROR,"Authenticated Gold epoch counters unavailable");
  result.pushKV("merit_target_q16",uint64_t(*q));result.pushKV("segments",uint64_t(science.policy->Definition().segments));
  result.pushKV("merit_target_numerator",science.policy->Definition().evidence.target_numerator.convert_to<std::string>());
  result.pushKV("merit_target_denominator",science.policy->Definition().evidence.target_denominator.convert_to<std::string>());
  const auto hourly=ConfiguredNativeHourlyMerit(manager.GetConsensus().hashGenesisBlock);
  if(hourly&&tip.GetMedianTimePast()>=hourly->median_time){
    result.pushKV("merit_retarget_mode","hourly_complete_returns_c1");
    result.pushKV("merit_retarget_activation_mtp",hourly->median_time);
    result.pushKV("merit_retarget_minimum_q16",uint64_t(55U*32768U));
  }else if(HourlyGoldTargetActive(GoldChainRulesFor(manager.GetConsensus().hashGenesisBlock),tip.GetMedianTimePast())){
    result.pushKV("merit_retarget_mode","hourly_audited_tickets");
    result.pushKV("merit_retarget_minimum_q16",uint64_t(55U*32768U));
  }else if(const auto retarget=ConfiguredElapsedRetarget(manager.GetConsensus().hashGenesisBlock)){
    result.pushKV("merit_retarget_mode",int64_t(tip.nHeight)+1>=retarget->height?"elapsed_mtp_bounded":"gold_median_legacy");
    result.pushKV("merit_retarget_activation_height",retarget->height);
    result.pushKV("merit_retarget_half_life_seconds",uint64_t(retarget->half_life_seconds));
    result.pushKV("merit_retarget_minimum_q16",uint64_t(retarget->higher_floor_q16&&tip.GetMedianTimePast()>=retarget->higher_floor_activation_mtp?std::max(retarget->retained_floor_q16,retarget->higher_floor_q16):retarget->retained_floor_q16));
  }
  result.pushKV("range_origin",TicketGridOrigin(range.policy->Definition()).convert_to<std::string>());result.pushKV("ticket_width",range.policy->Definition().width.convert_to<std::string>());result.pushKV("range_limit",range.policy->Definition().limit.value_or(range.policy->Definition().origin+range.policy->Definition().width*range.policy->Definition().slots).convert_to<std::string>());result.pushKV("selection_window",range.policy->Definition().selection_window);
  if(GoldChainRulesFor(manager.GetConsensus().hashGenesisBlock).SelfReservation())
    result.pushKV("self_reservation_seconds",uint64_t(ReservedSeconds(manager.GetConsensus().hashGenesisBlock.GetHex(),GetTime()))); // gold_chain_rules.py reserved_seconds
  if(budget.schedule.scan.request.allow_time_leases)
    result.pushKV("ticket_lease_seconds",NativeTimedTicketLeaseSeconds);
   result.pushKV("active_lease_count",uint64_t(total_active));result.pushKV("lease_offset",offset);int64_t index=0,taken=0;UniValue leases{UniValue::VARR};for(const auto& lease:leases_to_show){if(selected&&lease.owner.Id()!=*selected)continue;if(index++<offset)continue;if(taken++>=limit)break;
   UniValue item{UniValue::VOBJ};item.pushKV("request",lease.owner.Id().GetHex());item.pushKV("start",lease.assignment.start.convert_to<std::string>());
   item.pushKV("end",lease.assignment.end.convert_to<std::string>());item.pushKV("issued",lease.issued);
   if(lease.time_lease){
    item.pushKV("deadline_clock","median_chain_time");item.pushKV("issued_time",lease.time_lease->issued);
    item.pushKV("deadline_time",lease.time_lease->deadline);item.pushKV("lease_seconds",lease.owner.Request().lease_seconds);
   }else{item.pushKV("deadline_clock","ledger_height");item.pushKV("deadline",lease.deadline);}
   item.pushKV("state",lease.report_root?"submitted_pending_audits":"assigned");if(lease.report_root)item.pushKV("report_root",lease.report_root->GetHex());
   const Integer number=(lease.assignment.start-TicketGridOrigin(range.policy->Definition()))/range.policy->Definition().width+1;item.pushKV("ticket_number",number.convert_to<std::string>());
   item.pushKV("miner_script",HexStr(lease.owner.Request().miner));item.pushKV("reward_script",HexStr(lease.owner.Request().reward));leases.push_back(item);
  }result.pushKV("leases",leases);return result;
 }};
}
RPCMethod getpgnticketrequest(){
 return RPCMethod{"getpgnticketrequest","Create a native ticket challenge; an optional active-ancestor anchor preserves signing across concurrent tip updates.",{
  {"miner",RPCArg::Type::STR,RPCArg::Optional::NO,"Native signing address"},
  {"reward",RPCArg::Type::STR,RPCArg::Optional::OMITTED,"Native reward address; defaults to miner"},
  {"signature",RPCArg::Type::STR,RPCArg::Optional::OMITTED,"Canonical base64 BIP322 simple signature of returned challenge"},
  {"anchor",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Previously returned active-chain anchor; defaults to current tip"}},
 RPCResult{RPCResult::Type::OBJ,"","Public challenge/request",{
  {RPCResult::Type::STR,"schema","Ticket request RPC contract"},
  {RPCResult::Type::NUM,"request_body_version","Signed request body version"},
  {RPCResult::Type::STR,"deadline_clock","ledger_height or median_chain_time"},
  {RPCResult::Type::NUM,"lease_seconds","Zero for legacy height contracts; fixed duration for timed contracts"},
  {RPCResult::Type::STR_HEX,"genesis","Native genesis"},{RPCResult::Type::STR_HEX,"anchor","Signed active-chain anchor"},
  {RPCResult::Type::NUM,"anchor_height","Current parent height"},{RPCResult::Type::STR_HEX,"request_id","Exact signed request ID"},
  {RPCResult::Type::STR,"challenge","Message to sign with native wallet signmessage"},
  {RPCResult::Type::STR_HEX,"miner_script","Exact signing script"},{RPCResult::Type::STR_HEX,"reward_script","Exact signed reward script"},
  {RPCResult::Type::STR_HEX,"envelope",true,"Present only after actual signature verification; no inclusion/eligibility claim"}}},RPCExamples{""},
 [](const RPCMethod&,const JSONRPCRequest& request)->UniValue{
  auto& manager=EnsureAnyChainman(request.context);LOCK(cs_main);RequireNative(manager);auto& tip=Tip(manager);
  const CBlockIndex* anchor=&tip;
  if(!request.params[3].isNull()){
   const auto text=request.params[3].get_str();const auto hash=uint256::FromHex(text);
   if(!hash||hash->IsNull()||hash->GetHex()!=text)throw JSONRPCError(RPC_INVALID_PARAMETER,"Canonical active-chain anchor required");
   anchor=manager.m_blockman.LookupBlockIndex(*hash);
   if(!anchor||anchor->nHeight>tip.nHeight||tip.GetAncestor(anchor->nHeight)!=anchor||!anchor->IsValid(BLOCK_VALID_SCRIPTS))
    throw JSONRPCError(RPC_INVALID_PARAMETER,"Ticket anchor is not on the active verified chain");
  }
  const auto miner=DecodeDestination(request.params[0].get_str());
  const auto reward=request.params[1].isNull()?miner:DecodeDestination(request.params[1].get_str());
  if(!IsValidDestination(miner)||!IsValidDestination(reward))throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY,"Valid native miner/reward addresses required");
  const auto& budget=manager.m_options.pgn_candidate_science_budget->schedule.scan.request;
  TicketRequest ticket{manager.GetConsensus().hashGenesisBlock,anchor->GetBlockHash(),anchor->nHeight,GetScriptForDestination(miner),GetScriptForDestination(reward)};
  if(budget.allow_time_leases)ticket.lease_seconds=NativeTimedTicketLeaseSeconds;
  const auto id=TicketRequestIdentity(ticket,budget);if(!id)throw JSONRPCError(RPC_INVALID_PARAMETER,"Invalid native request structure");
  const auto challenge=ScriptWorkChallenge({ticket.chain,*id,ticket.anchor},ticket.miner,{budget.miner_bytes,budget.signature_bytes});
  if(!challenge)throw JSONRPCError(RPC_INVALID_PARAMETER,"Native script is not supported for a ticket proof");
  UniValue result{UniValue::VOBJ};result.pushKV("schema","PGN_TICKET_REQUEST_RPC_V2");result.pushKV("request_body_version",ticket.lease_seconds?2:1);result.pushKV("deadline_clock",ticket.lease_seconds?"median_chain_time":"ledger_height");result.pushKV("lease_seconds",ticket.lease_seconds);result.pushKV("genesis",ticket.chain.GetHex());result.pushKV("anchor",ticket.anchor.GetHex());result.pushKV("anchor_height",ticket.anchor_height);
  result.pushKV("request_id",id->GetHex());result.pushKV("challenge",*challenge);result.pushKV("miner_script",HexStr(ticket.miner));result.pushKV("reward_script",HexStr(ticket.reward));
  if(!request.params[2].isNull()){
   const auto input=request.params[2].get_str();if(input.size()>4*((budget.signature_bytes+2)/3))throw JSONRPCError(RPC_INVALID_PARAMETER,"Signature exceeds native capacity");
   const auto signature=DecodeBase64(input);if(!signature||EncodeBase64(*signature)!=input)throw JSONRPCError(RPC_INVALID_PARAMETER,"Canonical base64 signature required");
   const auto envelope=BuildTicketRequestEnvelope(ticket,*signature,budget);
   if(!envelope.envelope)throw JSONRPCError(RPC_VERIFY_ERROR,"Invalid native ticket signature or anchor; refresh the challenge");
   result.pushKV("envelope",HexStr(envelope.envelope->Script()));
  }return result;
 }};
}
RPCMethod getpgnbootstraptemplate(){
 return RPCMethod{"getpgnbootstraptemplate","Build native coordination work and any exact reserved audit page at the actual parent. No work acceptance, search, spends or caller-selected range. At most256 supplied signed request scripts.",{
  {"requests",RPCArg::Type::ARR,RPCArg::Optional::OMITTED,"Native signed request envelopes",{{"script",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Canonical request script bytes"}}}},
 RPCResult{RPCResult::Type::OBJ,"","Public native work",{
  {RPCResult::Type::STR,"schema","Template schema"},{RPCResult::Type::STR_HEX,"genesis","Native genesis"},
  {RPCResult::Type::STR_HEX,"parent","Exact parent"},{RPCResult::Type::NUM,"height","Proposed height"},
  {RPCResult::Type::STR_HEX,"header","Exactly112 serialized native bytes with counter0"},
  {RPCResult::Type::STR_HEX,"block","Whole proposed block, counter0; NOT accepted work"},
  {RPCResult::Type::STR_HEX,"numeric_target","256bit little-digest arithmetic target, printed big endian"},
  {RPCResult::Type::NUM,"nonce_offset","Counter offset in header bytes"},{RPCResult::Type::NUM,"nonce_bytes","Counter byte count"},
  {RPCResult::Type::BOOL,"work_verified","Alwaysfalse: submitblock must verify the actual work"}}},RPCExamples{""},
 [](const RPCMethod&,const JSONRPCRequest& request)->UniValue{
  auto& manager=EnsureAnyChainman(request.context);LOCK(cs_main);RequireNative(manager);auto& active=manager.ActiveChainstate();auto& tip=Tip(manager);
  if(tip.nHeight==std::numeric_limits<int32_t>::max())throw JSONRPCError(RPC_MISC_ERROR,"Native height domain exhausted");
  const auto& budget=*manager.m_options.pgn_candidate_bootstrap_budget;
  if (budget.gold_only) throw JSONRPCError(RPC_MISC_ERROR, "This network accepts only Gold blocks after genesis");
  const auto history=ReadOwnHistory(manager);
   const auto& science_budget=*manager.m_options.pgn_candidate_science_budget;
   const auto monetary=ReadChainMonetaryPolicy(active.CoinsTip(),tip,history.archive,science_budget.schedule.archive,science_budget.policy);
   if(!monetary.policy)throw JSONRPCError(RPC_MISC_ERROR,"Coordination monetary policy held");
   const bool continuation=budget.ledger_continuation||(monetary.policy->Audits()&&monetary.policy->Activation()&&monetary.policy->Activation()->coordination_after_gold);
  const auto ledger_phase=InspectNativeBootstrapPhase(active.CoinsTip(),tip,budget.maximum_phase_blocks);
   if(!NativeLedgerAllowsCoordination(ledger_phase,continuation))
    throw JSONRPCError(RPC_MISC_ERROR,"Native ledger phase is held or unavailable");
  CMutableTransaction cb;cb.vin.resize(1);cb.vin[0].prevout.SetNull();cb.vin[0].scriptSig=CScript{}<<(tip.nHeight+1)<<OP_0;
  size_t remaining=MAX_BLOCK_WEIGHT/WITNESS_SCALE_FACTOR;
  if(!request.params[0].isNull()){
   const auto& scripts=request.params[0].get_array();if(scripts.size()>256)throw JSONRPCError(RPC_INVALID_PARAMETER,"Template request count exceeds local capacity256");
   for(const auto& entry:scripts.getValues()){
    const auto text=entry.get_str();if(!IsHex(text)||text.size()>2*remaining)throw JSONRPCError(RPC_INVALID_PARAMETER,"Request scripts exceed canonical hex/body capacity");
    remaining-=text.size()/2;const auto bytes=ParseHex(text);cb.vout.emplace_back(0,CScript{bytes.begin(),bytes.end()});
   }
  }
  if(cb.vout.empty())cb.vout.emplace_back(0,CScript{}<<OP_RETURN<<Bytes{'P','G','N','B','O','O','T'});
  CBlock block;block.nVersion=4;block.hashPrevBlock=tip.GetBlockHash();block.nTime=NextHeaderTime(tip);
  block.nBits=manager.GetConsensus().pgn_native_proof->bootstrap_bits;block.nNonce=NativeBootstrapNonce(0);block.vtx={MakeTransactionRef(cb)};block.hashMerkleRoot=BlockMerkleRoot(block);
   const NativeAuditSettlementContext settlement_context{history.archive,science_budget.policy,science_budget.schedule,science_budget.signature};
   const auto settlement=PrepareNativeAuditCoordinationPlan(active.CoinsTip(),tip,block,*monetary.policy,settlement_context);
   if(!settlement)throw JSONRPCError(RPC_MISC_ERROR,"Coordination audit settlement held");
   cb.vout.insert(cb.vout.end(),settlement->page.outputs.begin(),settlement->page.outputs.end());
   if(settlement->page.receipt)cb.vout.emplace_back(0,*settlement->page.receipt);
    if(settlement->page.activation)cb.vout.emplace_back(0,*settlement->page.activation);
   block.vtx[0]=MakeTransactionRef(cb);block.hashMerkleRoot=BlockMerkleRoot(block);
   if(GetBlockWeight(block)>MAX_BLOCK_WEIGHT)throw JSONRPCError(RPC_INVALID_PARAMETER,"Native template exceeds actual block weight");
  const auto proposed=VerifyProposedTicketRequests(active.CoinsTip(),tip,*history.registry,block,budget.requests.scan,budget.requests.maximum_total_requests);
  if(!proposed.batch)throw JSONRPCError(RPC_VERIFY_ERROR,"Supplied request is invalid, duplicate, stale or already confirmed");
  const auto& science=*manager.m_options.pgn_candidate_science_budget;
  if(!VerifyProposedNativeWorkDuties(active.CoinsTip(),tip,history.archive,*proposed.batch,
       science.policy,science.schedule,science.signature))
    throw JSONRPCError(RPC_VERIFY_ERROR,"Native audit service is required before requesting another search range; refresh work duty status");
  if(!VerifyProposedNativeReportCommitments(active.CoinsTip(),tip,history.archive,block,science.policy,science.schedule,science.signature)||
     !VerifyProposedNativeAuditEvents(active.CoinsTip(),tip,history.archive,block,science.policy,science.schedule,science.signature))
    throw JSONRPCError(RPC_VERIFY_ERROR,"Report commitment is invalid, stale or conflicts with confirmed history");
  const auto target=CanonicalBootstrapHashTarget(block.nBits);if(!target)throw JSONRPCError(RPC_MISC_ERROR,"Native bootstrap target unavailable");
  UniValue result{UniValue::VOBJ};result.pushKV("schema","PGN_NATIVE112_BOOTSTRAP_TEMPLATE1");result.pushKV("genesis",manager.GetConsensus().hashGenesisBlock.GetHex());
  result.pushKV("parent",tip.GetBlockHash().GetHex());result.pushKV("height",tip.nHeight+1);result.pushKV("header",HexHeader(block));result.pushKV("block",HexBlock(block));
  result.pushKV("numeric_target",target->GetHex());result.pushKV("nonce_offset",82);result.pushKV("nonce_bytes",8);result.pushKV("work_verified",false);return result;
 }};
}

std::optional<CScript> ReadNativeGoldScript(const UniValue& value, size_t maximum)
{
    if (value.isNull()) return {};
    const auto encoded=value.get_str();
    if (encoded.empty() || encoded.size()%2 || encoded.size()/2>maximum || !IsHex(encoded))
        throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected a bounded Gold script");
    const auto raw=ParseHex(encoded);
    if (HexStr(raw)!=encoded) throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected canonical Gold script hex");
    return CScript{raw.begin(),raw.end()};
}

struct CertifiedAuditPayout {
    CScript authorization;
    std::vector<CTxOut> payments;
};

CertifiedAuditPayout ReadCertifiedAuditPayout(const UniValue& value, size_t legacy_max_outputs)
{
    if (!value.isObject() || value.size()!=2 || !value["authorization"].isStr() || !value["payments"].isArray())
        throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected one audit payout authorization and its payment array");
    const auto authorization=ReadNativeGoldScript(value["authorization"],audit_payout_pages::MaximumAuthorizationBytes+32);
    CScript::const_iterator cursor;
    opcodetype opcode;
    const bool paged=authorization && (compact_gold_audit::wire_detail::IsTag(
        *authorization,cursor,opcode,certified_audit_settlement::PagedTag) ||
        compact_gold_audit::wire_detail::IsTag(*authorization,cursor,opcode,certified_audit_settlement::FrontierTag));
    if (!authorization || (!paged && !compact_gold_audit::wire_detail::IsTag(
            *authorization,cursor,opcode,certified_audit_settlement::ExplicitCutoffTag)))
        throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected a certified audit payout output script");
    const auto& inputs=value["payments"].get_array();
    // Reject impossible input sizes before copying scripts. The assembled
    // block's full weight is checked again with the winner and all other data.
    const auto max_outputs=paged ? MAX_BLOCK_WEIGHT/(WITNESS_SCALE_FACTOR*GetSerializeSize(CTxOut{})) : legacy_max_outputs;
    if (!inputs.size() || inputs.size()>max_outputs)
        throw JSONRPCError(RPC_INVALID_PARAMETER,"Audit payout output count is outside the consensus budget");
    CertifiedAuditPayout payout{*authorization,{}};
    payout.payments.reserve(inputs.size());
    size_t weight=WITNESS_SCALE_FACTOR*GetSerializeSize(CTxOut{0,*authorization});
    for (const auto& input : inputs.getValues()) {
        if (!input.isObject() || input.size()!=2 || !input["amount_atomic"].isStr() || !input["script"].isStr())
            throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected an exact audit amount and recipient script");
        const auto& amount=input["amount_atomic"].get_str();
        CAmount atomic{};
        const auto read=std::from_chars(amount.data(),amount.data()+amount.size(),atomic);
        if (amount.empty() || amount.front()<'1' || amount.front()>'9' || read.ec!=std::errc{} ||
            read.ptr!=amount.data()+amount.size() || atomic<=0 || atomic>PGN_MAX_SUPPLY_ATOMIC)
            throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected a positive canonical atomic audit amount");
        const auto script=ReadNativeGoldScript(input["script"],MAX_SCRIPT_SIZE);
        if (!script || script->IsUnspendable())
            throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected a spendable audit recipient script");
        payout.payments.emplace_back(atomic,*script);
        weight+=WITNESS_SCALE_FACTOR*GetSerializeSize(payout.payments.back());
        if (weight>MAX_BLOCK_WEIGHT)
            throw JSONRPCError(RPC_INVALID_PARAMETER,"Audit payouts exceed the block weight budget");
    }
    return payout;
}

compact_gold_audit::Hash ReadNativeGoldBatchRoot(const UniValue& value)
{
    if (!value.isStr()) throw JSONRPCError(RPC_INVALID_PARAMETER,"Gold report commitment required");
    const auto encoded=value.get_str();
    if (encoded.size()!=64 || !IsHex(encoded))
        throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected a 32-byte Gold report commitment");
    const auto raw=ParseHex(encoded);
    if (HexStr(raw)!=encoded || std::all_of(raw.begin(),raw.end(),[](unsigned char c){return c==0;}))
        throw JSONRPCError(RPC_INVALID_PARAMETER,"Invalid Gold report commitment");
    compact_gold_audit::Hash root;
    std::copy(raw.begin(),raw.end(),root.begin());
    return root;
}

Integer ReadGoldCandidateInteger(const UniValue& value)
{
    const auto decimal=value.get_str();
    if(decimal.empty()||decimal.size()>78||(decimal.front()=='0'&&decimal.size()>1)||
       !std::ranges::all_of(decimal,[](char digit){return digit>='0'&&digit<='9';}))
        throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected a canonical Gold candidate integer");
    const Integer result{decimal};
    if(result>=(Integer{1}<<256))
        throw JSONRPCError(RPC_INVALID_PARAMETER,"Gold candidate integer exceeds 256 bits");
    return result;
}

#include <pgn/native_compact_gold_rpc.inc>
#include <pgn/native_gold_rosette_rpc.inc>
#include <pgn/native_compact_gold_early_preview.inc>

RPCMethod getpgnscientificwork(){
 return RPCMethod{"getpgnscientificwork","Prepare a public scientific challenge from own current history and policies. No caller-selected range or target; no admission or search.",{
  {"request_id",RPCArg::Type::STR_HEX,RPCArg::Optional::NO,"Confirmed request ID"},
  {"report_root",RPCArg::Type::STR_HEX,RPCArg::Optional::NO,"32 raw commitment bytes, canonical lowercase hex; zero may be used to inspect the contract"},
  {"audit_commitment",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Private retained planned audit commitment bound to the current parent"},
  {"gold_claim",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Signed compact winning report claim"},
  {"gold_batch",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Commitment containing the winning report"},
  {"gold_candidate",RPCArg::Type::OBJ,RPCArg::Optional::OMITTED,"Exact individual Gold within the owned report",{
   {"lower_prime",RPCArg::Type::STR,RPCArg::Optional::NO,"Canonical lower endpoint"},
   {"gap",RPCArg::Type::STR,RPCArg::Optional::NO,"Canonical gap width"}}}},
 RPCResult{RPCResult::Type::OBJ,"","Actual parent-bound scientific work",{
  {RPCResult::Type::STR,"schema","Schema"},{RPCResult::Type::STR_HEX,"genesis","Native chain"},{RPCResult::Type::STR_HEX,"parent","Current parent"},
  {RPCResult::Type::NUM,"height","Candidate height"},{RPCResult::Type::STR_HEX,"request_id","Confirmed request"},{RPCResult::Type::STR_HEX,"ticket","Raw ticket bytes"},
  {RPCResult::Type::STR,"start","Inclusive owned lower-prime bound"},{RPCResult::Type::STR,"length","Exact owned width"},{RPCResult::Type::NUM,"segments","Report segments"},
  {RPCResult::Type::STR_HEX,"report_root","Raw report root"},{RPCResult::Type::STR_HEX,"work_id","Context identity"},{RPCResult::Type::STR,"challenge","BIP322 message to sign"},
  {RPCResult::Type::STR_HEX,"miner_script","Actual authenticated signing script"},{RPCResult::Type::STR_HEX,"reward_script","Actual authenticated payout script"},
  {RPCResult::Type::STR,"target_numerator","Exact merit numerator"},{RPCResult::Type::STR,"target_denominator","Exact merit denominator"},
  {RPCResult::Type::OBJ,"gold_candidate",true,"Exact individual Gold included in the signing challenge",{
   {RPCResult::Type::STR,"lower_prime","Canonical lower endpoint"},{RPCResult::Type::STR,"gap","Canonical gap width"}}},
  {RPCResult::Type::STR_HEX,"claimed_gold_block",true,"Block that already claimed this gap at the accepted parent"},
  {RPCResult::Type::BOOL,"one_payment_per_gap",true,"The next block pays a gap once only, as a Gold or as a rosette"},
  {RPCResult::Type::NUM,"header_time",true,"Exact candidate timestamp used for the merit quote"},
  {RPCResult::Type::STR_HEX,"science_policy_script","Canonical complete current science policy for exact builder decoding"},
  {RPCResult::Type::OBJ,"native_audit_service",/*optional=*/true,"Confirmed request's native service accounting; no new audit assignment",{
   {RPCResult::Type::STR,"schema","Receipt schema"},{RPCResult::Type::BOOL,"enforced","Whether this confirmed request was subject to the native service gate"},
   {RPCResult::Type::STR_HEX,"request_id","Consuming search request"},{RPCResult::Type::STR_HEX,"view_parent","Authenticated observation tip"},
   {RPCResult::Type::STR_HEX,"issuance_block","Canonical block containing this request"},{RPCResult::Type::NUM,"issuance_height","Request inclusion height"},
   {RPCResult::Type::ARR,"credits","Zero through two one-use audit deliveries consumed by this request",{
    {RPCResult::Type::OBJ,"","Consumed audit credit",{
     {RPCResult::Type::STR_HEX,"request_id","Foreign report request"},{RPCResult::Type::NUM,"slot","Audit slot"},
     {RPCResult::Type::NUM,"attempt","Audit attempt"},{RPCResult::Type::STR_HEX,"commitment","Delivered answer commitment"}}}}}}},
  {RPCResult::Type::BOOL,"accepted","Always false; public work is not admission"}}},RPCExamples{""},
 [](const RPCMethod&,const JSONRPCRequest& request)->UniValue{
  auto& manager=EnsureAnyChainman(request.context);LOCK(cs_main);RequireNative(manager);auto& active=manager.ActiveChainstate();auto& tip=Tip(manager);
  if(tip.nHeight==std::numeric_limits<int32_t>::max())throw JSONRPCError(RPC_MISC_ERROR,"Native height exhausted");
  const auto idText=request.params[0].get_str(),rootText=request.params[1].get_str();const auto id=uint256::FromHex(idText);
  if(!id||id->GetHex()!=idText||rootText.size()!=64||!IsHex(rootText)||HexStr(ParseHex(rootText))!=rootText)throw JSONRPCError(RPC_INVALID_PARAMETER,"Canonical32byte request and report root required");
  Digest root{};const auto rootBytes=ParseHex(rootText);std::copy(rootBytes.begin(),rootBytes.end(),root.begin());
  const auto history=ReadOwnHistory(manager);const auto& budget=*manager.m_options.pgn_candidate_science_budget;
  const auto range=ReadChainRangePolicy(active.CoinsTip(),tip,history.archive,budget.schedule.archive,budget.policy);
  const auto science=ReadChainSciencePolicy(active.CoinsTip(),tip,history.archive,budget.schedule.archive,budget.policy,
      &budget.schedule,&budget.signature,ReplayCacheStorage::MemoryOnly);
  if(!range.policy||!science.policy)throw JSONRPCError(RPC_MISC_ERROR,"Own native policies held");
  const auto allocation=DeriveNativeCandidateReservation(active.CoinsTip(),tip,*range.policy,history.archive,budget.schedule,*id);
  auto reservation=allocation.reservation;
  const bool planned=!reservation;
  const auto& candidate=request.params[5];
  if(!candidate.isNull()&&(!NativeGoldFollowupsActive(range.policy->Chain(),tip,budget)||!planned||
                          !request.params[2].isNull()||!candidate.isObject()||candidate.size()!=2))
   throw JSONRPCError(RPC_INVALID_PARAMETER,"Individual Gold is unavailable for this reservation");
  if (const auto script=ReadNativeGoldScript(request.params[3],budget.maximum_script_bytes)) {
   if (!NativeArchiveFreeGold(range.policy->Chain()) || !planned || !request.params[2].isNull())
    throw JSONRPCError(RPC_INVALID_PARAMETER,"Compact claim unavailable for this reservation");
   CMutableTransaction quote;
   quote.vout.emplace_back(0,*script);
   const auto claim=compact_gold_audit::ReadGoldClaim(CTransaction{quote},{budget.maximum_payload_bytes,1,budget.signature});
   if (!claim || claim->request!=*id || claim->proof.scientific_root!=root)
    throw JSONRPCError(RPC_INVALID_PARAMETER,"Gold claim differs from the requested report");
   const auto ledger=ReadNativeAuditLedger(active.CoinsTip(),tip,history.archive,budget.policy,budget.schedule,budget.signature);
   if (!ledger || ledger->contains(*id)) throw JSONRPCError(RPC_VERIFY_ERROR,"Gold report is already projected");
   const auto batch=ReadNativeGoldBatchRoot(request.params[4]);
   reservation=DeriveNativeCompactGoldReservation(active.CoinsTip(),tip,*range.policy,history.archive,budget.schedule.archive,
       budget.signature,*claim,batch).reservation;
  } else if (!request.params[4].isNull()) {
   throw JSONRPCError(RPC_INVALID_PARAMETER,"A Gold batch requires a signed claim");
  } else if(!candidate.isNull()){
   const auto ledger=ReadNativeAuditLedger(active.CoinsTip(),tip,history.archive,budget.policy,budget.schedule,budget.signature);
   if(ledger)reservation=ReadAuditedGoldFollowup(active.CoinsTip(),tip,history.archive,*range.policy,budget,*ledger,*id,root);
  } else if(planned){
   auto ledger=ReadNativeAuditLedger(active.CoinsTip(),tip,history.archive,budget.policy,budget.schedule,budget.signature);
   if(ledger&&!request.params[2].isNull()){
    const auto encoded=request.params[2].get_str();
    if(encoded.size()!=64||!IsHex(encoded)||HexStr(ParseHex(encoded))!=encoded||
       !CompactAuditOpeningActive(range.policy->Chain(),tip))
     throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected a canonical private audit commitment");
    Digest commitment{};
    const auto decoded=ParseHex(encoded);
    std::copy(decoded.begin(),decoded.end(),commitment.begin());
    const auto witness=history.archive.LoadCompactAuditOpenings(range.policy->Chain(),commitment);
    if(!witness||HashCompactAuditOpenings(range.policy->Chain(),tip.GetBlockHash(),*witness,true)!=commitment||
       !audit_opening_candidate::ApplyPlannedAuditWitness(*ledger,active.CoinsTip(),tip,tip,*range.policy,
                                                          history.archive,budget.schedule,budget.signature,*witness,
                                                          CompactAuditOpeningMaxBytes))
     throw JSONRPCError(RPC_VERIFY_ERROR,"Planned audit evidence unavailable at current parent");
   }
   if(ledger){
    const auto observed=ledger->find(*id);
    if(root==Digest{}&&observed!=ledger->end()&&observed->second.planned_lane&&observed->second.details_root)
     root=*observed->second.details_root;
    reservation=DeriveNativePlannedReservation(active.CoinsTip(),tip,*range.policy,*ledger,*id,root).reservation;
   }
  }else if(!request.params[2].isNull()){
   throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected a planned reservation for private audit commitment");
  }
  if(!reservation)throw JSONRPCError(RPC_VERIFY_ERROR,"Request is not eligible at current parent");
  const auto judged=ReadTicketSciencePolicy(active.CoinsTip(),tip,history.archive,budget,*reservation,*science.policy);
  if(!judged)throw JSONRPCError(RPC_MISC_ERROR,"Target of the start of the ticket held");
  const auto context=NativeProfiledWorkContext(active.CoinsTip(),tip,*range.policy,*judged,*reservation,root);
  if(!context)throw JSONRPCError(RPC_MISC_ERROR,"Native science context held");
  const auto work=candidate.isNull()?ScientificWorkIdentity(*context):AuditedGoldWorkIdentity(*context,
      ReadGoldCandidateInteger(candidate["lower_prime"]),ReadGoldCandidateInteger(candidate["gap"]));
  const auto challenge=work?ScriptWorkChallenge({context->chain,*work,tip.GetBlockHash()},reservation->MinerScript(),budget.signature):std::nullopt;
  const auto policy=BuildCandidateSciencePolicyEnvelope(judged->Definition(),budget.policy);
  if(!work||!challenge||!policy)throw JSONRPCError(RPC_MISC_ERROR,"Native scientific challenge unavailable");
  UniValue out{UniValue::VOBJ};out.pushKV("schema","PGN_NATIVE_SCIENTIFIC_WORK1");
  out.pushKV("genesis",context->chain.GetHex());out.pushKV("parent",tip.GetBlockHash().GetHex());out.pushKV("height",tip.nHeight+1);out.pushKV("request_id",idText);
  out.pushKV("ticket_number",((reservation->Start()-TicketGridOrigin(range.policy->Definition()))/range.policy->Definition().width+1).convert_to<std::string>());
  out.pushKV("ticket",HexStr(context->range.ticket_id));out.pushKV("start",context->range.start.convert_to<std::string>());out.pushKV("length",context->range.length.convert_to<std::string>());
  out.pushKV("segments",uint64_t(context->range.segments));out.pushKV("report_root",HexStr(root));out.pushKV("work_id",work->GetHex());out.pushKV("challenge",*challenge);
  out.pushKV("miner_script",HexStr(reservation->MinerScript()));out.pushKV("reward_script",HexStr(reservation->RewardScript()));out.pushKV("target_numerator",context->policy.target_numerator.convert_to<std::string>());
  out.pushKV("target_denominator",context->policy.target_denominator.convert_to<std::string>());out.pushKV("science_policy_script",HexStr(*policy));out.pushKV("accepted",false);
  if(!candidate.isNull()){
   out.pushKV("gold_candidate",candidate);
   const auto fact=ScientificGapFactKey(ReadGoldCandidateInteger(candidate["lower_prime"]),
      ReadGoldCandidateInteger(candidate["gap"]),context->policy.encoding);
   auto existing=active.CoinsTip().GetPgnFact(fact);
   if(OnePaymentPerGap(GoldChainRulesFor(context->chain),tip.GetMedianTimePast())){
    out.pushKV("one_payment_per_gap",true);
    if(!existing)existing=active.CoinsTip().GetPgnFact(GoldRosetteFactKey(context->chain,fact));
   }
   if(existing)out.pushKV("claimed_gold_block",existing->block.GetHex());
  }
  if(planned)return out;
  const auto& owner=allocation.reservation->Lease().owner.Request();
  const auto confirmed=LookupConfirmedRequest(active.CoinsTip(),tip,*history.registry,*id);
  if(confirmed.verdict!=RequestRegistryVerdict::ReadyAtParent||!confirmed.location)throw JSONRPCError(RPC_MISC_ERROR,"Confirmed request location held");
  const auto* issued=tip.GetAncestor(confirmed.location->height);
  if(!issued||!issued->phashBlock||issued->GetBlockHash()!=confirmed.location->block||!issued->IsValid(BLOCK_VALID_SCRIPTS))
   throw JSONRPCError(RPC_MISC_ERROR,"Confirmed request inclusion held");
  const auto activation=ConfiguredNativeWorkDutyActivation(manager.GetConsensus().hashGenesisBlock);const bool enforced=activation&&confirmed.location->height>=activation->height&&issued->pprev&&!HasPrivateCreditlessParent(*issued->pprev,activation->chain);
  UniValue service{UniValue::VOBJ};service.pushKV("schema","PGN_NATIVE_ASSIGNED_AUDIT_SERVICE_V1");service.pushKV("enforced",enforced);
  service.pushKV("request_id",idText);service.pushKV("view_parent",tip.GetBlockHash().GetHex());
  service.pushKV("issuance_block",issued->GetBlockHash().GetHex());service.pushKV("issuance_height",confirmed.location->height);
  UniValue credits{UniValue::VARR};
  if(enforced){
   const auto duties=ReadNativeWorkDutyState(active.CoinsTip(),tip,history.archive,budget.policy,budget.schedule,budget.signature,
       *activation,ReplayCacheStorage::MemoryOnly);
   if(!duties)throw JSONRPCError(RPC_MISC_ERROR,"Confirmed audit service accounting held");
   for(const auto& [ref,consumer]:duties->spent){
    if(consumer!=*id)continue;
    const auto found=duties->audits.find(ref.report);
    if(credits.size()>=2||found==duties->audits.end()||ref.slot>1)throw JSONRPCError(RPC_MISC_ERROR,"Confirmed audit service reference held");
    const auto& job=found->second.jobs[ref.slot];
    if(!job||job->actor!=owner.miner||job->attempt!=ref.attempt||job->commitment!=ref.commitment)
     throw JSONRPCError(RPC_MISC_ERROR,"Confirmed audit service delivery held");
    UniValue row{UniValue::VOBJ};row.pushKV("request_id",ref.report.GetHex());row.pushKV("slot",uint64_t(ref.slot));
    row.pushKV("attempt",uint64_t(ref.attempt));row.pushKV("commitment",ref.commitment);credits.push_back(row);
   }
  }
  service.pushKV("credits",credits);out.pushKV("native_audit_service",service);return out;
 }};
}
RPCMethod getpgnscientifictemplate(){
 return RPCMethod{"getpgnscientifictemplate","Reverify supplied scientific proof at the actual parent and construct its exact native payout. No search or acceptance; submitblock remains authoritative.",{
  {"proof_script",RPCArg::Type::STR_HEX,RPCArg::Optional::NO,"Canonical native science proof script"},
  {"audit_commitment",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Previously verified detached audit commitment at this parent"},
  {"ticket_plan_commitment",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Private ticket plan commitment at this parent"},
  {"ticket_report_commitment",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Private prepared ticket report batch commitment at this parent"},
  {"gold_claim",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Signed compact winning report claim"},
  {"gold_batch",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Merkle root of reports committed by this Gold"},
  {"gold_audits",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Self-contained audit proofs for this Gold"},
  {"successor_plan",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Canonical Gold successor plan output script"},
  {"successor_approvals",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Canonical Gold successor approvals output script"},
  {"gold_rosettes",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Canonical eligible rosette claims"},
  {"early_gold_audits",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Verified early receipts in the Gold witness"},
  {"certified_audit_payout",RPCArg::Type::OBJ,RPCArg::Optional::OMITTED,"Branch-scoped authorization and exact payments",{
    {"authorization",RPCArg::Type::STR_HEX,RPCArg::Optional::NO,"Canonical audit certificate output script"},
    {"payments",RPCArg::Type::ARR,RPCArg::Optional::NO,"Exact authorized payment outputs",{
      {"payment",RPCArg::Type::OBJ,RPCArg::Optional::OMITTED,"One audit output",{
        {"amount_atomic",RPCArg::Type::STR,RPCArg::Optional::NO,"Positive amount in atomic units"},
      {"script",RPCArg::Type::STR_HEX,RPCArg::Optional::NO,"Spendable native recipient script"}}}}}}},
  {"header_time",RPCArg::Type::NUM,RPCArg::Optional::OMITTED,"Exact header time from getpgnscientificwork"},
  {"lease_handover",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Branch-authorized Gold lease handover output script (PGN/GOLD/LEASE-EPOCH/3, PGN/GOLD/LEASE-EPOCH/4, lease_handover_multi_proof, Gold lease successor)"},
  {"a2_deposits",RPCArg::Type::ARR,RPCArg::Optional::OMITTED,"Assigned report deposits in internal request order",{
    {"deposit",RPCArg::Type::STR_HEX,RPCArg::Optional::NO,"Canonical A2 deposit script"}}}},
 RPCResult{RPCResult::Type::OBJ,"","Verified candidate only",{
  {RPCResult::Type::STR,"schema","Schema"},{RPCResult::Type::STR_HEX,"parent","Current parent"},{RPCResult::Type::NUM,"height","Candidate height"},
  {RPCResult::Type::STR_HEX,"hash","Candidate hash"},{RPCResult::Type::STR_HEX,"block","Whole native block"},{RPCResult::Type::STR,"winner_atomic","Exact native payout including configured fee share"},
   {RPCResult::Type::STR,"subsidy_atomic","Native Gold winner subsidy; fees are not issuance"},{RPCResult::Type::STR,"fees_atomic","Exact selected transaction fees"},{RPCResult::Type::STR,"winner_fee_atomic","Configured native share of transaction fees"},
  {RPCResult::Type::NUM,"merit_target_q16","Actual next threshold"},{RPCResult::Type::BOOL,"work_verified","Whole candidate scientific mathematics and payout checked"},
  {RPCResult::Type::BOOL,"accepted","Always false; only actual native submission can accept"}}},RPCExamples{""},
 [](const RPCMethod&,const JSONRPCRequest& request)->UniValue{
  auto& manager=EnsureAnyChainman(request.context);LOCK(cs_main);RequireNative(manager);auto& active=manager.ActiveChainstate();auto& tip=Tip(manager);
  if(tip.nHeight==std::numeric_limits<int32_t>::max())throw JSONRPCError(RPC_MISC_ERROR,"Native height exhausted");const auto& budget=*manager.m_options.pgn_candidate_science_budget;
  const auto text=request.params[0].get_str();if(text.empty()||text.size()>2*budget.maximum_script_bytes||!IsHex(text))throw JSONRPCError(RPC_INVALID_PARAMETER,"Bounded canonical proof hex required");
  const auto bytes=ParseHex(text);if(HexStr(bytes)!=text)throw JSONRPCError(RPC_INVALID_PARAMETER,"Canonical proof hex required");
  const auto history=ReadOwnHistory(manager);const auto money=ReadChainMonetaryPolicy(active.CoinsTip(),tip,history.archive,budget.schedule.archive,budget.policy);
  const auto science=ReadChainSciencePolicy(active.CoinsTip(),tip,history.archive,budget.schedule.archive,budget.policy,
      &budget.schedule,&budget.signature,ReplayCacheStorage::MemoryOnly);
  const auto target=science.policy?NativeScientificHeaderTarget(*science.policy):std::nullopt;
  if(!money.policy||!target)throw JSONRPCError(RPC_MISC_ERROR,"Actual monetary policy or target held");
  Bytes early;
  if (!request.params[10].isNull()) {
    const auto wire = request.params[10].get_str();
    if (wire.empty() || wire.size()>2*MAX_BLOCK_WEIGHT || !IsHex(wire))
      throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected a bounded early Gold audit witness");
    early=ParseHex(wire);
    if (HexStr(early)!=wire || !compact_gold_audit::kzg_preview::VerifyEarlyGoldWitness(early,tip,manager,active.CoinsTip(),history.archive))
      throw JSONRPCError(RPC_VERIFY_ERROR,"Early Gold receipts not qualified on the current branch");
  }
  CMutableTransaction cb;cb.vin.resize(1);cb.vin[0].prevout.SetNull();cb.vin[0].scriptSig=CScript{}<<(tip.nHeight+1)<<OP_0;cb.vout.emplace_back(0,CScript{bytes.begin(),bytes.end()});
  const auto append_commitment=[&](int parameter,std::string_view tag){
   if(request.params[parameter].isNull())return;
   const auto root=request.params[parameter].get_str();
   if(root.size()!=64||!IsHex(root)||HexStr(ParseHex(root))!=root ||
      !CompactAuditOpeningActive(manager.GetConsensus().hashGenesisBlock,tip))
    throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected a canonical private Gold commitment");
   cb.vout.emplace_back(0,CScript{}<<OP_RETURN<<Bytes{tag.begin(),tag.end()}<<ParseHex(root));
  };
  append_commitment(1,DetachedAuditSettlementTag);
  append_commitment(2,pgn::core::audit_opening_candidate::TICKET_LANE_PLAN_TAG);
  append_commitment(3,pgn::core::audit_opening_candidate::TICKET_REPORT_BATCH_TAG);
  if (const auto rosettes=ReadNativeGoldScript(request.params[9],budget.maximum_script_bytes)) {
    if (!NativeArchiveFreeGold(manager.GetConsensus().hashGenesisBlock))
      throw JSONRPCError(RPC_INVALID_PARAMETER,"Rosettes are unavailable on this network");
    cb.vout.emplace_back(0,*rosettes);
    const auto decoded=ReadGoldRosetteOutputs(CTransaction{cb},{budget.maximum_payload_bytes,
        budget.maximum_coinbase_outputs,budget.maximum_payload_bytes,budget.maximum_payload_bytes,
        NativeGoldFollowupsActive(manager.GetConsensus().hashGenesisBlock,tip,budget)});
    if (!decoded || decoded->empty()) throw JSONRPCError(RPC_INVALID_PARAMETER,"Invalid Gold rosette claims");
  }
  if (!request.params[4].isNull() || !request.params[5].isNull() || !request.params[6].isNull()) {
    const auto& chain=manager.GetConsensus().hashGenesisBlock;
    if (!NativeArchiveFreeGold(chain) || !request.params[1].isNull() || !request.params[2].isNull() ||
        !request.params[3].isNull())
      throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected a block-only Gold proof format");
    const auto claim=ReadNativeGoldScript(request.params[4],budget.maximum_script_bytes);
    const auto audits=ReadNativeGoldScript(request.params[6],budget.maximum_script_bytes);
    if (claim) {
      cb.vout.emplace_back(0,*claim);
      if (!compact_gold_audit::HasGoldClaim(CTransaction{cb}))
        throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected a winning Gold claim");
    }
    if (!request.params[5].isNull())
      cb.vout.emplace_back(0,compact_gold_audit::BuildReportBatchRootScript(ReadNativeGoldBatchRoot(request.params[5])));
    if (audits) {
      cb.vout.emplace_back(0,*audits);
      if (!compact_gold_audit::HasReceiptScript(CTransaction{cb}))
        throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected self-contained Gold audit proofs");
    }
  }
  const auto rules = GoldChainRulesFor(manager.GetConsensus().hashGenesisBlock);
  const bool needs_deposits = !request.params[4].isNull() && AutonomousAuditsActive(rules, tip.nHeight + 1);
  if (needs_deposits != !request.params[14].isNull())
    throw JSONRPCError(RPC_INVALID_PARAMETER,"Deposit version does not match the claim height");
  if (needs_deposits) {
    const auto& deposits = request.params[14].get_array();
    if (deposits.empty() || deposits.size() > budget.maximum_coinbase_outputs)
      throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected one deposit per report");
    uint64_t remaining = MAX_BLOCK_WEIGHT / WITNESS_SCALE_FACTOR;
    for (const auto& value : deposits.getValues()) {
      const auto script = ReadNativeGoldScript(value, std::min(remaining, budget.maximum_script_bytes));
      if (!script || !compact_gold_audit::IsAutonomousDeposit(*script, PayableGapsKnown(rules, NextHeaderTime(tip))))
        throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected a bounded A2 deposit script");
      remaining -= script->size();
      cb.vout.emplace_back(0, *script);
    }
  }
  if (!request.params[7].isNull() || !request.params[8].isNull()) {
    if (!NativeArchiveFreeGold(manager.GetConsensus().hashGenesisBlock) || request.params[4].isNull())
      throw JSONRPCError(RPC_INVALID_PARAMETER,"A successor plan needs a block-only Gold claim");
    using namespace compact_gold_audit;
    const auto successor=ReadNativeGoldScript(request.params[7],MaximumSuccessorPlanBytes + 32);
    const auto approvals=ReadNativeGoldScript(request.params[8],MaximumPlanApprovalBytes + 32);
    if (!successor || !approvals || HasEmbeddedPlanTag(CTransaction{cb},audit_opening_candidate::TICKET_LANE_PLAN_TAG))
      throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected the successor plan and approvals once");
    cb.vout.emplace_back(0,*successor);
    cb.vout.emplace_back(0,*approvals);
    const auto next=ReadEmbeddedTicketPlan(CTransaction{cb},budget.signature,SuccessorPlanTag);
    if (!next) throw JSONRPCError(RPC_INVALID_PARAMETER,"Invalid successor ticket plan");
    const auto root=audit_opening_candidate::TicketLanePlanRoot(*next,manager.GetConsensus().hashGenesisBlock,tip.GetBlockHash());
    const auto tag=audit_opening_candidate::TICKET_LANE_PLAN_TAG;
    cb.vout.emplace_back(0,CScript{} << OP_RETURN << Bytes{tag.begin(),tag.end()} << Bytes{root.begin(),root.end()});
    const auto range=ReadChainRangePolicy(active.CoinsTip(),tip,history.archive,budget.schedule.archive,budget.policy);
    if (!range.policy) throw JSONRPCError(RPC_MISC_ERROR,"Authenticated range policy is unavailable");
    const auto anchor=NextGoldPlanHeight(active.CoinsTip(),tip,CTransaction{cb},history.archive,
                                        budget.schedule.archive,*range.policy,budget.signature);
    if (!anchor || *anchor!=tip.nHeight+1)
      throw JSONRPCError(RPC_VERIFY_ERROR,"Successor ticket plan does not have valid branch-scoped approvals");
  }
  if (const auto handover=ReadNativeGoldScript(request.params[13],budget.maximum_script_bytes)) {
    if (!UsesGoldTestnet(manager.GetConsensus().hashGenesisBlock) ||
        !request.params[7].isNull() || !request.params[8].isNull())
      throw JSONRPCError(RPC_INVALID_PARAMETER,"Gold lease handover requires the active ticket plan");
    cb.vout.emplace_back(0,*handover);
    const CTransaction candidate{cb};
    if (!compact_gold_audit::HasGoldLeaseHandover(candidate) &&
        !compact_gold_audit::HasGoldLeaseSuccessor(candidate))
      throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected a Gold lease handover or successor output");
  }
  std::optional<CertifiedAuditPayout> certified;
  if (!request.params[11].isNull()) {
    if (!NativeArchiveFreeGold(manager.GetConsensus().hashGenesisBlock) || request.params[4].isNull() ||
        !money.policy->Audits() || !money.policy->Audits()->grouped ||
        !certified_audit_settlement::UsesCertifiedSettlement(*money.policy,tip))
      throw JSONRPCError(RPC_INVALID_PARAMETER,"Certified audit payouts require a block-only Gold claim");
    certified=ReadCertifiedAuditPayout(request.params[11],money.policy->Audits()->page_outputs);
    cb.vout.emplace_back(0,certified->authorization);
  }
  const auto winner_index=cb.vout.size();
  if (certified) {
    // Reserve the first positive output for the winner while the consensus
    // routine authenticates the following outputs. The quote replaces it.
    cb.vout.emplace_back(1,CScript{} << OP_TRUE);
    cb.vout.insert(cb.vout.end(),certified->payments.begin(),certified->payments.end());
  }
  CBlock block;block.nVersion=4;block.hashPrevBlock=tip.GetBlockHash();
  block.nTime=NextHeaderTime(tip);
  block.nBits=*target;block.nNonce=0;
  CMutableTransaction science_coinbase{cb};
  std::optional<uint256> early_reserved;
  if (!early.empty()) {
    early_reserved=compact_gold_audit::GoldAuditWitnessReservation(early);
    science_coinbase.vin.front().scriptWitness.stack={Bytes{early_reserved->begin(),early_reserved->end()},early};
  }
  block.vtx={MakeTransactionRef(std::move(science_coinbase))};block.hashMerkleRoot=BlockMerkleRoot(block);
  if(GetBlockWeight(block)>MAX_BLOCK_WEIGHT)throw JSONRPCError(RPC_INVALID_PARAMETER,"Proof exceeds block weight");
  const auto checked=VerifyNativeCandidateBlockScience(active.CoinsTip(),tip,history.archive,block,budget);
  if(!checked.candidate)throw JSONRPCError(RPC_VERIFY_ERROR,"Scientific proof rejected at current parent");
  const NativeAuditSettlementContext audit_context{history.archive,budget.policy,budget.schedule,budget.signature,
      [&](const CBlockIndex& parent,int32_t first,int32_t last,NativeAuditLedger& ledger) {
          return AppendAcceptedEarlyGoldAudits(manager,active.CoinsTip(),history.archive,parent,first,last,ledger);
      }};
  const auto quote=PrepareNativeScienceMonetaryPlan(active.CoinsTip(),tip,block,*checked.candidate,*money.policy,&audit_context);
  if(!quote)throw JSONRPCError(RPC_VERIFY_ERROR,"Native monetary plan held");
  cb.vout.resize(winner_index);
  cb.vout.emplace_back(quote->WinnerSubsidy(),quote->Recipient());
  cb.vout.insert(cb.vout.end(),quote->Audit().outputs.begin(),quote->Audit().outputs.end());
  if(quote->Audit().receipt)cb.vout.emplace_back(0,*quote->Audit().receipt);
  block.vtx[0]=MakeTransactionRef(cb);
  // Generate the maintained Core commitment before selection, so the reserved
  // native coinbase weight includes its actual witness and commitment output.
  manager.GenerateCoinbaseCommitment(block,&tip);
  auto options=node::ReadMiningArgs(EnsureAnyArgsman(request.context));
  if(!options)throw JSONRPCError(RPC_MISC_ERROR,"Local block assembly options invalid");
  {
   // What the Gold block leaves of its 2 MB goes to the waiting transactions, counted by weight: never less than
   // their size, so they cannot push the block over its limit. 32 units: growth of the transaction count.
   const uint64_t added=early.empty()?0:GetSizeOfCompactSize(early.size())+early.size();
   const uint64_t held=GetSerializeSize(TX_WITH_WITNESS(block))+added+32;
   if(held>MAX_BLOCK_SERIALIZED_SIZE)
    throw JSONRPCError(RPC_INVALID_PARAMETER,"Early Gold witness would exceed the block budget");
   const uint64_t transactions=std::min<uint64_t>(options->block_max_weight.value_or(MAX_BLOCK_SERIALIZED_SIZE),
    MAX_BLOCK_SERIALIZED_SIZE-held);
   options->block_max_weight=GetBlockWeight(block)+32+transactions;
  }
  auto selected=node::BlockAssembler{active,&EnsureAnyMemPool(request.context),*options}.SelectTransactionsForBlock(std::move(block));
  CAmount actual_fees{};
  for(const CAmount fee:selected->vTxFees){
   if(!manager.GetConsensus().amount_rules||!manager.GetConsensus().amount_rules->CanAdd(actual_fees,fee))throw JSONRPCError(RPC_VERIFY_ERROR,"Selected transaction fee domain invalid");
   actual_fees+=fee;
  }
  const auto fee_share=QuoteNativeWinnerFees(actual_fees,money.policy->Definition());
  if(!fee_share||*fee_share>PGN_MAX_SUPPLY_ATOMIC-quote->WinnerSubsidy())throw JSONRPCError(RPC_VERIFY_ERROR,"Native transaction fee policy held");
  block=std::move(selected->block);CMutableTransaction final_cb{*block.vtx.front()};
  final_cb.vout.at(winner_index).nValue=quote->WinnerSubsidy()+*fee_share;
  block.vtx.front()=MakeTransactionRef(std::move(final_cb));
  // The seed already has a Core commitment, satisfying this helper's
  // precondition. Rebuild witness/Merkle commitments after body/payout changes.
  node::RegenerateCommitments(block,manager);
  if (early_reserved) {
    const int index=GetWitnessCommitmentIndex(block);
    if(index<0)throw JSONRPCError(RPC_VERIFY_ERROR,"Gold coinbase has no Core witness commitment");
    const auto witness_root=BlockWitnessMerkleRoot(block);
    const auto digest=(HashWriter{}<<witness_root<<*early_reserved).GetHash();
    CMutableTransaction tagged{*block.vtx.front()};
    tagged.vin.front().scriptWitness.stack={Bytes{early_reserved->begin(),early_reserved->end()},std::move(early)};
    auto& output=tagged.vout[index].scriptPubKey;
    std::copy(digest.begin(),digest.end(),output.begin()+6);
    block.vtx.front()=MakeTransactionRef(std::move(tagged));
    block.hashMerkleRoot=BlockMerkleRoot(block);
  }
  block.fChecked=false;block.checked_amount_max.reset();block.m_checked_merkle_root=false;block.m_checked_witness_commitment=false;
  if(GetBlockWeight(block)>MAX_BLOCK_WEIGHT||GetSerializeSize(TX_WITH_WITNESS(block))>MAX_BLOCK_SERIALIZED_SIZE)throw JSONRPCError(RPC_INVALID_PARAMETER,"Final candidate exceeds block weight");
  const auto finalCheck=VerifyNativeCandidateBlockScience(active.CoinsTip(),tip,history.archive,block,budget);
  const auto finalQuote=finalCheck.candidate?PrepareNativeScienceMonetaryPlan(active.CoinsTip(),tip,block,*finalCheck.candidate,*money.policy,&audit_context):std::nullopt;
  if(!finalQuote||!VerifyNativeScienceCoinbase(*finalQuote,block,actual_fees))throw JSONRPCError(RPC_VERIFY_ERROR,"Final native candidate verification failed");
  // Use the maintained native ConnectBlock path in a disposable child: actual
  // UTXOs, maturity, locks, scripts, witness and fees authorize no DB mutation.
  const auto final_hash=block.GetHash();CBlockIndex proposed{block};proposed.phashBlock=&final_hash;
  proposed.pprev=&tip;proposed.nHeight=tip.nHeight+1;proposed.nTx=block.vtx.size();proposed.nStatus=BLOCK_VALID_TRANSACTIONS;proposed.BuildSkip();
  CCoinsViewCache child{&active.CoinsTip()};BlockValidationState state;
  if(!active.ConnectScientificCandidateBlock(block,state,&proposed,child,*finalCheck.candidate,true))throw JSONRPCError(RPC_VERIFY_ERROR,"Final native body rejected: "+state.ToString());
  UniValue out{UniValue::VOBJ};out.pushKV("schema","PGN_NATIVE_SCIENTIFIC_TEMPLATE1");out.pushKV("parent",tip.GetBlockHash().GetHex());out.pushKV("height",tip.nHeight+1);
  out.pushKV("hash",block.GetHash().GetHex());out.pushKV("block",HexBlock(block));out.pushKV("winner_atomic",std::to_string(finalQuote->WinnerSubsidy()+*fee_share));out.pushKV("subsidy_atomic",std::to_string(finalQuote->WinnerSubsidy()));out.pushKV("fees_atomic",std::to_string(actual_fees));out.pushKV("winner_fee_atomic",std::to_string(*fee_share));out.pushKV("merit_target_q16",uint64_t(block.nBits));out.pushKV("work_verified",true);out.pushKV("accepted",false);return out;
 }};
}

RPCMethod getpgnreportcommit(){
 return RPCMethod{"getpgnreportcommit","Create an owner-signed immutable report commitment at the current parent. This grants no audit acceptance or coins.",{
  {"request_id",RPCArg::Type::STR_HEX,RPCArg::Optional::NO,"Confirmed automatically assigned request"},
  {"report_root",RPCArg::Type::STR_HEX,RPCArg::Optional::NO,"Canonical report commitment hash"},
  {"signature",RPCArg::Type::STR,RPCArg::Optional::OMITTED,"Canonical base64 BIP322 signature of returned challenge"}},
 RPCResult{RPCResult::Type::OBJ,"","Public report commitment",{
  {RPCResult::Type::STR_HEX,"genesis","Native genesis"},{RPCResult::Type::STR_HEX,"parent","Exact current parent"},
  {RPCResult::Type::STR_HEX,"request_id","Confirmed request"},{RPCResult::Type::STR_HEX,"ticket","Derived ticket"},
  {RPCResult::Type::STR_HEX,"report_root","Committed report hash"},{RPCResult::Type::STR_HEX,"report_id","Stable commitment identity"},
  {RPCResult::Type::STR,"challenge","BIP322 message to sign"},{RPCResult::Type::STR_HEX,"envelope",true,"Present only after owner verification"},
  {RPCResult::Type::BOOL,"accepted","Always false: neither inclusion nor audits have occurred"}}},RPCExamples{""},
 [](const RPCMethod&,const JSONRPCRequest& request)->UniValue{
  auto& manager=EnsureAnyChainman(request.context);LOCK(cs_main);RequireNative(manager);auto& active=manager.ActiveChainstate();auto& tip=Tip(manager);
  const auto request_text=request.params[0].get_str(),root_text=request.params[1].get_str();
  const auto id=uint256::FromHex(request_text),root=uint256::FromHex(root_text);
  if(!id||id->IsNull()||id->GetHex()!=request_text||!root||root->IsNull()||root->GetHex()!=root_text)
    throw JSONRPCError(RPC_INVALID_PARAMETER,"Canonical nonzero request and report hashes required");
  const auto history=ReadOwnHistory(manager);const auto& b=*manager.m_options.pgn_candidate_science_budget;
  const auto policy=ReadChainRangePolicy(active.CoinsTip(),tip,history.archive,b.schedule.archive,b.policy);
  const auto reservation=policy.policy?DeriveNativeCandidateReservation(active.CoinsTip(),tip,*policy.policy,history.archive,b.schedule,*id):CandidateReservationCheck{CandidateReservationVerdict::HistoryHeld,{},{}};
  if(!reservation.reservation)throw JSONRPCError(RPC_INVALID_PARAMETER,"Request has no current authenticated automatic ticket");
  const auto previous=ReadConfirmedNativeReports(active.CoinsTip(),tip,history.archive,b.schedule);
  if(!previous)throw JSONRPCError(RPC_MISC_ERROR,"Own report history held");
  const auto old=previous->find(*id);
  if(old!=previous->end()&&old->second.commitment.root!=*root)throw JSONRPCError(RPC_VERIFY_ERROR,"An immutable report is already committed for this attempt");
  NativeReportCommitment report{*id,reservation.reservation->Ticket(),*root,tip.GetBlockHash(),{}};
  const auto identity=NativeReportWorkIdentity(policy.policy->Chain(),report);const auto& owner=reservation.reservation->Lease().owner.Request().miner;
  const auto challenge=ScriptWorkChallenge({policy.policy->Chain(),identity,report.parent},owner,b.signature);
  if(!challenge)throw JSONRPCError(RPC_MISC_ERROR,"Report signing challenge unavailable");
  UniValue out{UniValue::VOBJ};out.pushKV("genesis",policy.policy->Chain().GetHex());out.pushKV("parent",report.parent.GetHex());out.pushKV("request_id",id->GetHex());
  out.pushKV("ticket",HexStr(std::span<const unsigned char>{report.ticket.begin(),32}));out.pushKV("report_root",root->GetHex());out.pushKV("report_id",identity.GetHex());out.pushKV("challenge",*challenge);out.pushKV("accepted",false);
  if(!request.params[2].isNull()){
   const auto input=request.params[2].get_str();
   if(input.size()>4*((b.signature.signature_bytes+2)/3))throw JSONRPCError(RPC_INVALID_PARAMETER,"Signature exceeds capacity");
   const auto signature=DecodeBase64(input);
   if(!signature||EncodeBase64(*signature)!=input||!VerifyScriptWork({policy.policy->Chain(),identity,report.parent},owner,*signature,b.signature).proof)
    throw JSONRPCError(RPC_VERIFY_ERROR,"Report signature does not match its ticket owner at this parent");
   report.signature=*signature;const auto envelope=BuildNativeReportEnvelope(report);
   if(!envelope)throw JSONRPCError(RPC_INVALID_PARAMETER,"Report envelope exceeds canonical bounds");out.pushKV("envelope",HexStr(*envelope));
  }return out;
 }};
}
RPCMethod getpgnreports(){
 return RPCMethod{"getpgnreports","Read committed report roots from authenticated current-branch history. Expected audit counts and report salts are not published.",{{"offset",RPCArg::Type::NUM,RPCArg::Default{0},"First report in current branch order"},{"limit",RPCArg::Type::NUM,RPCArg::Default{100},"Page size, 1 through 100"},{"request_id",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Exact report request lookup"}},
 RPCResult{RPCResult::Type::ARR,"","Confirmed report commitments",{{RPCResult::Type::OBJ,"","Report",{
  {RPCResult::Type::STR_HEX,"request_id","Owner request"},{RPCResult::Type::STR_HEX,"ticket","Assigned ticket"},
  {RPCResult::Type::STR_HEX,"report_root","Immutable report commitment"},{RPCResult::Type::STR_HEX,"block","Confirming block"},{RPCResult::Type::STR_HEX,"miner_script","Authenticated report owner"},
  {RPCResult::Type::NUM,"height","Confirmation height"},{RPCResult::Type::STR,"state","Pending independent audits"},
  {RPCResult::Type::BOOL,"scientific_accepted","False until independent evidence is verified"}}}}},RPCExamples{""},
 [](const RPCMethod&,const JSONRPCRequest& request)->UniValue{
  auto& manager=EnsureAnyChainman(request.context);LOCK(cs_main);RequireNative(manager);auto& tip=Tip(manager);const auto history=ReadOwnHistory(manager);
  const auto reports=ReadConfirmedNativeReports(manager.ActiveChainstate().CoinsTip(),tip,history.archive,manager.m_options.pgn_candidate_science_budget->schedule);
  if(!reports)throw JSONRPCError(RPC_MISC_ERROR,"Complete own report history unavailable");
  const auto offset=request.params[0].isNull()?0:request.params[0].getInt<int64_t>(),limit=request.params[1].isNull()?100:request.params[1].getInt<int64_t>();if(offset<0||limit<1||limit>100)throw JSONRPCError(RPC_INVALID_PARAMETER,"Bounded report page required");
  std::optional<uint256> selected;if(!request.params[2].isNull()){const auto text=request.params[2].get_str();selected=uint256::FromHex(text);if(!selected||selected->IsNull()||selected->GetHex()!=text)throw JSONRPCError(RPC_INVALID_PARAMETER,"Canonical report lookup required");}
  int64_t index=0,taken=0;UniValue result{UniValue::VARR};for(const auto& [id,r]:*reports){if(selected&&id!=*selected)continue;if(index++<offset)continue;if(taken++>=limit)break;
   const auto location=LookupConfirmedRequest(manager.ActiveChainstate().CoinsTip(),tip,*history.registry,id);
   if(!location.location)throw JSONRPCError(RPC_MISC_ERROR,"Confirmed report owner history unavailable");
   const auto owner_block=history.archive.Load(manager.ActiveChainstate().CoinsTip(),tip,location.location->height,manager.m_options.pgn_candidate_science_budget->schedule.archive);
   if(!owner_block.block||location.location->output>=owner_block.block->Coinbase()->vout.size())throw JSONRPCError(RPC_MISC_ERROR,"Report owner body unavailable");
   const auto owner=DecodeTicketRequestEnvelope(owner_block.block->Coinbase()->vout[location.location->output].scriptPubKey,manager.m_options.pgn_candidate_science_budget->schedule.scan.request);
   if(!owner.envelope||owner.envelope->Request().Id()!=id)throw JSONRPCError(RPC_MISC_ERROR,"Report owner authentication failed");
   UniValue row{UniValue::VOBJ};row.pushKV("request_id",id.GetHex());row.pushKV("ticket",HexStr(std::span<const unsigned char>{r.commitment.ticket.begin(),32}));row.pushKV("report_root",r.commitment.root.GetHex());
   row.pushKV("block",r.block.GetHex());row.pushKV("miner_script",HexStr(owner.envelope->Request().Request().miner));row.pushKV("height",r.height);row.pushKV("state","pending_independent_audits");row.pushKV("scientific_accepted",false);result.push_back(row);
  }return result;
 }};
}

RPCMethod getpgnauditevent(){
 return RPCMethod{"getpgnauditevent","Prepare a signed audit event. Assignment is automatic; answers remain hidden until both auditors commit. Nothing is accepted by this RPC.",{
  {"action",RPCArg::Type::STR,RPCArg::Optional::NO,"assign, commit, reveal, reveal_report, or enroll"},
  {"miner",RPCArg::Type::STR,RPCArg::Optional::NO,"Native signing address"},
  {"request_id",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Assigned report request; omitted for automatic assignment"},
  {"slot",RPCArg::Type::NUM,RPCArg::Optional::OMITTED,"Assigned audit slot"},
  {"attempt",RPCArg::Type::NUM,RPCArg::Optional::OMITTED,"Assigned attempt"},
  {"body",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Answer commitment or canonical reveal bytes"},
  {"signature",RPCArg::Type::STR,RPCArg::Optional::OMITTED,"Base64 BIP322 signature of returned challenge"},
  {"preceding_events",RPCArg::Type::ARR,RPCArg::Optional::OMITTED,"Already-signed audit envelopes preceding this proposal at the same parent; same stage only",{
   {"envelope",RPCArg::Type::STR_HEX,RPCArg::Optional::NO,"Canonical signed audit envelope"}}}},
 RPCResult{RPCResult::Type::OBJ,"","Audit event challenge",{
  {RPCResult::Type::BOOL,"available","False if no independent work is available"},
  {RPCResult::Type::STR_HEX,"genesis","Native genesis"},{RPCResult::Type::STR_HEX,"parent","Current parent for both available and unavailable results"},{RPCResult::Type::STR_HEX,"request_id",true,"Selected report"},
  {RPCResult::Type::NUM,"slot",true,"Selected slot"},{RPCResult::Type::NUM,"attempt",true,"Current attempt"},
  {RPCResult::Type::STR,"challenge",true,"Message to sign"},{RPCResult::Type::STR_HEX,"envelope",true,"Owner-verified event"},
  {RPCResult::Type::ARR,"ranges",true,"Five automatically assigned ranges",{{RPCResult::Type::OBJ,"","Partition",{
   {RPCResult::Type::NUM,"index","Partition index"},{RPCResult::Type::STR,"start","Inclusive lower bound"},{RPCResult::Type::STR,"end","Exclusive lower bound"}}}}},
  {RPCResult::Type::STR_HEX,"actor","Exact native signing script"},
  {RPCResult::Type::NUM,"proposal_context_version","Verified signed-prefix API version"},
  {RPCResult::Type::NUM,"preceding_event_count","Validated preceding envelopes"},
  {RPCResult::Type::BOOL,"accepted","Always false until block confirmation"}}},RPCExamples{""},
 [](const RPCMethod&,const JSONRPCRequest& request)->UniValue{
  auto& manager=EnsureAnyChainman(request.context);LOCK(cs_main);RequireNative(manager);auto& tip=Tip(manager);const auto history=ReadOwnHistory(manager);
  const auto& b=*manager.m_options.pgn_candidate_science_budget;auto ledger=ReadRpcAuditLedger(manager,history,tip);
  if(!ledger)throw JSONRPCError(RPC_MISC_ERROR,"Authenticated audit history held");
  const auto destination=DecodeDestination(request.params[1].get_str());if(!IsValidDestination(destination))throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY,"Native signing address required");
  NativeAuditEvent event;event.parent=tip.GetBlockHash();event.actor=GetScriptForDestination(destination);const auto action=request.params[0].get_str();
  if(action=="assign")event.action=NativeAuditAction::Assign;else if(action=="commit")event.action=NativeAuditAction::Commit;else if(action=="reveal")event.action=NativeAuditAction::Reveal;else if(action=="reveal_report")event.action=NativeAuditAction::ReportReveal;else if(action=="enroll")event.action=NativeAuditAction::Enroll;else throw JSONRPCError(RPC_INVALID_PARAMETER,"Unknown audit action");
  // Proposal-only shadow state. Every preceding envelope is authenticated
  // by the same native transition verifier used at actual block acceptance.
  // Do not expose an unconfirmed assignment->commit or commit->reveal path.
  // The bound is the existing coordination-template capacity (256 scripts),
  // with one slot reserved for the event currently being proposed.
  size_t preceding_count=0;
  if(!request.params[7].isNull()&&request.params[7].get_array().size()!=0){
   const auto& preceding=request.params[7].get_array();
   if(preceding.size()>=256)throw JSONRPCError(RPC_INVALID_PARAMETER,"Audit proposal context exceeds coordination template capacity");
   auto proposed=*ledger;size_t remaining=MAX_BLOCK_WEIGHT/WITNESS_SCALE_FACTOR;
   for(const auto& value:preceding.getValues()){
    const auto text=value.get_str();
    if(text.empty()||text.size()>2*remaining||!IsHex(text)||HexStr(ParseHex(text))!=text)
     throw JSONRPCError(RPC_INVALID_PARAMETER,"Bounded canonical preceding audit hex required");
    remaining-=text.size()/2;const auto bytes=ParseHex(text);const CScript script{bytes.begin(),bytes.end()};
    const auto prior=DecodeNativeAuditEnvelope(script);
    if(!prior)throw JSONRPCError(RPC_INVALID_PARAMETER,"Preceding event is not a valid audit envelope");
    const bool same_stage=(event.action==NativeAuditAction::Assign&&prior->action==NativeAuditAction::Assign)||
      (event.action==NativeAuditAction::Commit&&prior->action==NativeAuditAction::Commit)||
      ((event.action==NativeAuditAction::Reveal||event.action==NativeAuditAction::ReportReveal)&&
       (prior->action==NativeAuditAction::Reveal||prior->action==NativeAuditAction::ReportReveal));
    if(!same_stage)throw JSONRPCError(RPC_INVALID_PARAMETER,"Audit proposal prefix cannot cross confirmation stages");
    try{ApplyNativeAuditEvent(proposed,*prior,tip,manager.GetConsensus().hashGenesisBlock,b.signature);}
    catch(const std::exception& error){throw JSONRPCError(RPC_VERIFY_ERROR,std::string{"Preceding audit event rejected: "}+error.what());}
   }
   preceding_count=preceding.size();ledger=std::make_shared<NativeAuditLedger>(std::move(proposed));
  }
  UniValue out{UniValue::VOBJ};out.pushKV("accepted",false);
  out.pushKV("proposal_context_version",uint64_t{1});out.pushKV("preceding_event_count",uint64_t(preceding_count));
  out.pushKV("genesis",manager.GetConsensus().hashGenesisBlock.GetHex());out.pushKV("parent",tip.GetBlockHash().GetHex());out.pushKV("actor",HexStr(event.actor));
  if(event.action==NativeAuditAction::Assign){
   for(size_t i=2;i<6;++i)if(!request.params[i].isNull())throw JSONRPCError(RPC_INVALID_PARAMETER,"Audit assignment cannot select its report, partition or attempt");
   if(!NativeAuditEligible(*ledger,event.actor)){out.pushKV("available",false);out.pushKV("unavailable_reason","audit_permission_disabled");out.pushKV("reason","Audit permission is not enabled on this network");return out;}
   const auto selected=SelectNativeAudit(*ledger,event.actor,tip.nHeight,tip.GetMedianTimePast());
   if(!selected){out.pushKV("available",false);out.pushKV("unavailable_reason","no_eligible_independent_work");out.pushKV("reason","Waiting for eligible work from another operator");return out;}
   event.request=selected->first;event.slot=selected->second;const auto& previous=ledger->at(event.request).jobs[event.slot];event.attempt=previous?previous->attempt+1:0;
   event.body=NativeTimedAuditAssignmentBody();
  }else{
   if(request.params[2].isNull()||request.params[3].isNull()||request.params[4].isNull()||request.params[5].isNull())throw JSONRPCError(RPC_INVALID_PARAMETER,"Assigned request, slot, attempt and body required");
   const auto text=request.params[2].get_str();const auto id=uint256::FromHex(text);const auto slot=request.params[3].getInt<int64_t>(),attempt=request.params[4].getInt<int64_t>();
   if(!id||id->IsNull()||id->GetHex()!=text||slot<0||slot>1||attempt<0||attempt>std::numeric_limits<uint32_t>::max())throw JSONRPCError(RPC_INVALID_PARAMETER,"Invalid audit identity");
   event.request=*id;event.slot=slot;event.attempt=attempt;const auto encoded=request.params[5].get_str();if(encoded.size()>131072||!IsHex(encoded)||HexStr(ParseHex(encoded))!=encoded)throw JSONRPCError(RPC_INVALID_PARAMETER,"Bounded canonical body hex required");event.body=ParseHex(encoded);
   const auto found=ledger->find(event.request);
   if(event.action==NativeAuditAction::Enroll){if(event.request!=ledger->authority_request||event.actor!=ledger->authority)throw JSONRPCError(RPC_VERIFY_ERROR,"Participant admission requires the testnet authority");}
   else if(found==ledger->end())throw JSONRPCError(RPC_INVALID_PARAMETER,"Unknown confirmed report");
   else if(event.action==NativeAuditAction::ReportReveal){if(found->second.owner!=event.actor)throw JSONRPCError(RPC_VERIFY_ERROR,"Report belongs to another signer");}
   else {const auto& job=found->second.jobs[event.slot];if(!job||job->attempt!=event.attempt||job->actor!=event.actor)throw JSONRPCError(RPC_VERIFY_ERROR,"Audit belongs to another signer or attempt");}
  }
  const auto report_root=event.action==NativeAuditAction::Enroll?uint256{}:ledger->at(event.request).report.commitment.root;const auto identity=NativeAuditWorkIdentity(manager.GetConsensus().hashGenesisBlock,report_root,event);
  const auto challenge=ScriptWorkChallenge({manager.GetConsensus().hashGenesisBlock,identity,event.parent},event.actor,b.signature);if(!challenge)throw JSONRPCError(RPC_MISC_ERROR,"Audit signing challenge unavailable");
  out.pushKV("available",true);out.pushKV("request_id",event.request.GetHex());out.pushKV("slot",uint64_t(event.slot));out.pushKV("attempt",uint64_t(event.attempt));out.pushKV("challenge",*challenge);
  if(event.action==NativeAuditAction::Assign){
   const auto& report=ledger->at(event.request);const auto* seed=tip.GetAncestor(report.report.height+1);if(!seed)throw JSONRPCError(RPC_MISC_ERROR,"Post-report seed unavailable");
   const auto partitions=NativeAuditPartitions(report.report.commitment.root,seed->GetBlockHash());UniValue ranges{UniValue::VARR};
   for(auto index:partitions[event.slot]){UniValue row{UniValue::VOBJ};row.pushKV("index",uint64_t(index));row.pushKV("start",(report.range.start+report.range.length*index/100).convert_to<std::string>());row.pushKV("end",(report.range.start+report.range.length*(index+1)/100).convert_to<std::string>());ranges.push_back(row);}out.pushKV("ranges",ranges);out.pushKV("deadline_clock","median_chain_time");out.pushKV("issued_time",tip.GetMedianTimePast());out.pushKV("deadline_time",tip.GetMedianTimePast()+NativeAuditLeaseSeconds);out.pushKV("lease_seconds",NativeAuditLeaseSeconds);
  }
  if(!request.params[6].isNull()){
   const auto text=request.params[6].get_str();if(text.size()>4*((b.signature.signature_bytes+2)/3))throw JSONRPCError(RPC_INVALID_PARAMETER,"Audit signature exceeds bounds");const auto signature=DecodeBase64(text);if(!signature||EncodeBase64(*signature)!=text)throw JSONRPCError(RPC_INVALID_PARAMETER,"Canonical audit signature required");event.signature=*signature;
   try{auto proposed=*ledger;ApplyNativeAuditEvent(proposed,event,tip,manager.GetConsensus().hashGenesisBlock,b.signature);}catch(const std::exception& error){throw JSONRPCError(RPC_VERIFY_ERROR,error.what());}
   const auto envelope=BuildNativeAuditEnvelope(event);if(!envelope)throw JSONRPCError(RPC_VERIFY_ERROR,"Audit event exceeds wire bounds");out.pushKV("envelope",HexStr(*envelope));
  }return out;
 }};
}
RPCMethod getpgnparticipants(){
 return RPCMethod{"getpgnparticipants","Read public testnet operator membership from authenticated native history. Signing-address aliases share one operator identifier; this does not prove human independence.",{
  {"offset",RPCArg::Type::NUM,RPCArg::Default{0},"First participant in signing-script order"},
  {"limit",RPCArg::Type::NUM,RPCArg::Default{100},"Page size, 1 through 100"},
  {"signing_address",RPCArg::Type::STR,RPCArg::Optional::OMITTED,"Exact native signing-address lookup"}},
 RPCResult{RPCResult::Type::OBJ,"","Public membership at one native tip",{
  {RPCResult::Type::STR_HEX,"genesis","Native chain"},{RPCResult::Type::STR_HEX,"bestblockhash","Exact accepted parent"},
  {RPCResult::Type::NUM,"height","Ledger height"},{RPCResult::Type::NUM,"total","Total admitted signing identities"},
  {RPCResult::Type::STR_HEX,"authority_script",true,"Testnet authority signing script"},
  {RPCResult::Type::STR_HEX,"authority_request",true,"Authority admission anchor"},
  {RPCResult::Type::ARR,"participants","Public memberships",{{RPCResult::Type::OBJ,"","Participant",{
   {RPCResult::Type::STR_HEX,"signing_script","Signing script"},{RPCResult::Type::STR_HEX,"operator_id","Stable operator identity"},
   {RPCResult::Type::BOOL,"may_audit","Audit permission"}}}}}}},RPCExamples{""},
 [](const RPCMethod&,const JSONRPCRequest& request)->UniValue{
  auto& manager=EnsureAnyChainman(request.context);LOCK(cs_main);RequireNative(manager);auto& tip=Tip(manager);
  const auto offset=request.params[0].isNull()?0:request.params[0].getInt<int64_t>();
  const auto limit=request.params[1].isNull()?100:request.params[1].getInt<int64_t>();
  if(offset<0||limit<1||limit>100)throw JSONRPCError(RPC_INVALID_PARAMETER,"Bounded participant page required");
  std::optional<Bytes> selected;
  if(!request.params[2].isNull()){
   const auto address=DecodeDestination(request.params[2].get_str());
   if(!IsValidDestination(address))throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY,"Native signing address required");
   const auto script=GetScriptForDestination(address);selected=Bytes{script.begin(),script.end()};
  }
  const auto history=ReadOwnHistory(manager);const auto ledger=ReadRpcAuditLedger(manager,history,tip);
  if(!ledger)throw JSONRPCError(RPC_MISC_ERROR,"Authenticated participant history held");
  UniValue out{UniValue::VOBJ};out.pushKV("genesis",manager.GetConsensus().hashGenesisBlock.GetHex());
  out.pushKV("bestblockhash",tip.GetBlockHash().GetHex());out.pushKV("height",tip.nHeight);
  out.pushKV("total",uint64_t(ledger->participants.size()));
  out.pushKV("admission_mode",ledger->public_admission?"open":"registered");
  if(!ledger->authority.empty()){
   out.pushKV("authority_script",HexStr(ledger->authority));out.pushKV("authority_request",ledger->authority_request.GetHex());
  }
  UniValue rows{UniValue::VARR};int64_t skipped{};
  auto add=[&](const Bytes& script,const NativeAuditMembership& member){
   if(selected&&script!=*selected)return;if(skipped++<offset||rows.size()>=uint64_t(limit))return;
   UniValue row{UniValue::VOBJ};row.pushKV("signing_script",HexStr(script));row.pushKV("operator_id",member.operator_id.GetHex());
   row.pushKV("may_audit",ledger->public_admission||member.may_audit);rows.push_back(row);
  };
  if(selected){const auto found=ledger->participants.find(*selected);if(found!=ledger->participants.end())add(found->first,found->second);}
  else for(const auto& [script,member]:ledger->participants){if(rows.size()>=uint64_t(limit))break;add(script,member);}
  out.pushKV("participants",rows);return out;
 }};
}

RPCMethod getpgnworkdutystatus(){
 return RPCMethod{"getpgnworkdutystatus","Read the native two-audit service gate at one authenticated tip. This read neither assigns work nor activates consensus.",{
  {"signing_address",RPCArg::Type::STR,RPCArg::Optional::NO,"Native mining signing address"}},
 RPCResult{RPCResult::Type::OBJ,"","Bounded native work-duty status",{
  {RPCResult::Type::STR,"schema","Status schema"},{RPCResult::Type::STR_HEX,"genesis","Native chain"},
  {RPCResult::Type::STR_HEX,"bestblockhash","Exact accepted parent"},{RPCResult::Type::NUM,"height","Ledger height"},
  {RPCResult::Type::BOOL,"enforced","Whether the next request is governed by this activation"},
  {RPCResult::Type::STR,"status","Gate outcome or not_activated"},
  {RPCResult::Type::BOOL,"may_request",true,"Present only when native service accounting is active"},
  {RPCResult::Type::NUM,"activation_height",true,"Configured activation height"},
  {RPCResult::Type::NUM,"spent_credits",true,"Canonical one-use audit credits already consumed"},
  {RPCResult::Type::ARR,"credits",true,"At most two deterministically selected public audit deliveries",{
   {RPCResult::Type::OBJ,"","Audit credit",{
    {RPCResult::Type::STR_HEX,"request_id","Audited report request"},{RPCResult::Type::NUM,"slot","Audit slot"},
    {RPCResult::Type::NUM,"attempt","Current native attempt"},{RPCResult::Type::STR_HEX,"commitment","Public answer commitment"}}}}}}},RPCExamples{""},
 [](const RPCMethod&,const JSONRPCRequest& request)->UniValue{
  auto& manager=EnsureAnyChainman(request.context);LOCK(cs_main);RequireNative(manager);auto& tip=Tip(manager);
  const auto destination=DecodeDestination(request.params[0].get_str());
  if(!IsValidDestination(destination))throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY,"Native signing address required");
  const auto actor=GetScriptForDestination(destination);const auto activation=ConfiguredNativeWorkDutyActivation(manager.GetConsensus().hashGenesisBlock);
  UniValue out{UniValue::VOBJ};out.pushKV("schema","PGN_NATIVE_WORK_DUTY_STATUS_V1");
  out.pushKV("genesis",manager.GetConsensus().hashGenesisBlock.GetHex());out.pushKV("bestblockhash",tip.GetBlockHash().GetHex());out.pushKV("height",tip.nHeight);
  const bool enforced=activation&&int64_t(tip.nHeight)+1>=activation->height&&!HasPrivateCreditlessParent(tip,activation->chain);out.pushKV("enforced",enforced);
  if(!enforced){out.pushKV("status","not_activated");return out;}
  const auto history=ReadOwnHistory(manager);const auto& b=*manager.m_options.pgn_candidate_science_budget;
  const auto state=ReadNativeWorkDutyState(manager.ActiveChainstate().CoinsTip(),tip,history.archive,b.policy,b.schedule,b.signature,
      *activation,ReplayCacheStorage::MemoryOnly);
  if(!state)throw JSONRPCError(RPC_MISC_ERROR,"Authenticated work-duty history held");
  const auto selected=InspectAutomaticNativeWorkDuty(state->audits,tip,actor,state->spent,activation->first_assignment_height);
  std::string status;
  switch(selected.checked.verdict){
   case NativeDutyVerdict::Ready:status="ready";break;
   case NativeDutyVerdict::NotEligible:status="audit_permission_required";break;
   case NativeDutyVerdict::AuditRequired:status="audit_work_required";break;
   case NativeDutyVerdict::MissingClaim:status="audit_reference_required";break;
   case NativeDutyVerdict::AlreadySpent:status="audit_already_used";break;
   default:status="invalid_context";break;
  }
  out.pushKV("status",status);out.pushKV("may_request",selected.checked.proof.has_value());
  out.pushKV("activation_height",activation->height);out.pushKV("spent_credits",uint64_t(state->spent.size()));
  UniValue credits{UniValue::VARR};
  for(const auto& ref:selected.references){UniValue row{UniValue::VOBJ};row.pushKV("request_id",ref.report.GetHex());row.pushKV("slot",uint64_t(ref.slot));row.pushKV("attempt",uint64_t(ref.attempt));row.pushKV("commitment",ref.commitment);credits.push_back(row);}
  out.pushKV("credits",credits);return out;
 }};
}

static UniValue RpcAuditRanges(const NativeReportAudit& report,const NativeAuditJob& job,
    size_t slot,const CBlockIndex& tip)
{
 UniValue ranges{UniValue::VARR};
 std::vector<uint32_t> partitions(5);
 if(job.verified_gold_partitions){
  partitions.assign(job.verified_gold_partitions->begin(),job.verified_gold_partitions->end());
 }else if(!job.reveal.empty()){
  // Admission already checked these indices against the authenticated seed.
  // Gold dialogue uses signed quotes instead of the legacy successor hash.
  UniValue reveal;
  if(!reveal.read(job.reveal)||!reveal.isObject()||!reveal["partitions"].isArray()||
      reveal["partitions"].size()!=partitions.size())
   throw JSONRPCError(RPC_INTERNAL_ERROR,"Authenticated audit partitions are unavailable");
  for(size_t i=0;i<partitions.size();++i){
   const auto index=reveal["partitions"][i].getInt<int64_t>();
   if(index<0||index>=100)throw JSONRPCError(RPC_INTERNAL_ERROR,"Authenticated audit partition is out of range");
   partitions[i]=uint32_t(index);
  }
 }else{
  const auto* seed=tip.GetAncestor(report.report.height+1);
  if(!seed)return ranges;
  const auto historical=NativeAuditPartitions(report.report.commitment.root,seed->GetBlockHash())[slot];
  partitions.assign(historical.begin(),historical.end());
 }
 for(const auto index:partitions){
  UniValue range{UniValue::VOBJ};
  range.pushKV("index",uint64_t(index));
  range.pushKV("start",(report.range.start+report.range.length*index/100).convert_to<std::string>());
  range.pushKV("end",(report.range.start+report.range.length*(index+1)/100).convert_to<std::string>());
  ranges.push_back(range);
 }
 return ranges;
}

RPCMethod getpgngoldauditseed()
{
 return RPCMethod{"getpgngoldauditseed","Read the mathematical audit seed of an accepted Gold block.",{
  {"height",RPCArg::Type::NUM,RPCArg::Optional::NO,"Accepted Gold block height"},
  {"head_hash",RPCArg::Type::STR_HEX,RPCArg::Optional::NO,"Exact active chain tip"}},
 RPCResult{RPCResult::Type::OBJ,"","Confirmed Gold audit seed",{
  {RPCResult::Type::STR_HEX,"block","Accepted Gold block hash"},
  {RPCResult::Type::STR_HEX,"material","Canonical seed material"}}},RPCExamples{""},
 [](const RPCMethod&,const JSONRPCRequest& request)->UniValue{
  auto& manager=EnsureAnyChainman(request.context);LOCK(cs_main);RequireNative(manager);
  const auto& chain=manager.GetConsensus().hashGenesisBlock;
  auto& tip=Tip(manager);
  if (!NativeArchiveFreeGold(chain))
    throw JSONRPCError(RPC_MISC_ERROR,"The in-block Gold audit verifier is inactive");
  if (request.params[1].get_str()!=tip.GetBlockHash().GetHex())
    throw JSONRPCError(RPC_VERIFY_ERROR,"The accepted tip changed");
  const auto height=request.params[0].getInt<int32_t>();
  const auto* source=height>0 && height<=tip.nHeight?tip.GetAncestor(height):nullptr;
  if (!source) throw JSONRPCError(RPC_INVALID_PARAMETER,"The Gold height is not on the active chain");
  const auto& hash=source->GetBlockHash();
  const auto fact=manager.ActiveChainstate().CoinsTip().GetPgnFact(compact_gold_audit::GoldSeedFactKey(chain,hash));
  if (!fact || fact->block!=hash) throw JSONRPCError(RPC_VERIFY_ERROR,"The block has no verified Gold seed");
  UniValue result{UniValue::VOBJ};
  result.pushKV("block",hash.GetHex());
  result.pushKV("material",fact->work.GetHex());
  return result;
 }};
}

// One draw, as getpgngoldauditdraw reads it, with the chain's history, range policy and science policy read once by
// the caller: getpgngoldauditdraws reads every draw of a tip under one lock (bench 52, 21 Dec 2026: a node read about
// twenty draws one by one at each block, each one reading them again under cs_main, 12 to 14 s under load).
template<class History,class Ranges,class ScienceOf>
static UniValue PgnAuditDrawOf(ChainstateManager& manager,const History& history,const Ranges& ranges,ScienceOf&& science_of,
    const UniValue& range_v,const UniValue& actor_v,const UniValue& member_v) EXCLUSIVE_LOCKS_REQUIRED(cs_main)
{
  using namespace compact_gold_audit;
  const auto& chain=manager.GetConsensus().hashGenesisBlock;
  const auto& tip=Tip(manager);
  const auto rules=GoldChainRulesFor(chain);
  const auto range=range_v.getInt<uint64_t>();
  const auto& view=manager.ActiveChainstate().CoinsTip();
  const auto exact_hash=[](const UniValue& value,const char* what){
    const auto text=value.get_str();
    const auto hash=uint256::FromHex(text);
    if (!hash || hash->GetHex()!=text) throw JSONRPCError(RPC_INVALID_PARAMETER,what);
    return *hash;
  };
  // A report of a batch that is not its block's Gold: the caller names the block and the report. The draw
  // and the seed are computed as block validation computes them; the report's place in the batch is checked
  // when its receipt is (ReadOpenReportAudit).
  const bool batch_member=!member_v.isNull();
  std::optional<uint256> member_request,member_report;
  CScript member_owner;
  const CBlockIndex* claimed_at{nullptr};
  if (batch_member) {
    const auto& member=member_v.get_obj();
    const auto* block=manager.m_blockman.LookupBlockIndex(exact_hash(member["block"],"Expected an exact report block"));
    member_request=exact_hash(member["request_id"],"Expected an exact report request");
    member_report=exact_hash(member["report_id"],"Expected an exact report identity");
    const auto owner=ParseHex(member["owner"].get_str());
    if (owner.empty() || HexStr(owner)!=member["owner"].get_str())
      throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected an exact report owner script");
    member_owner=CScript{owner.begin(),owner.end()};
    if (!block || tip.GetAncestor(block->nHeight)!=block)
      throw JSONRPCError(RPC_VERIFY_ERROR,"The report's block is not on this branch");
    if (!ReportAuditsActive(rules,block->nHeight))
      throw JSONRPCError(RPC_VERIFY_ERROR,"This chain audits only the Gold of a block at this height");
    claimed_at=block;
  } else {
    const auto fact=view.GetPgnFact(GoldPhysicalClaimKey(chain,range));
    claimed_at=fact?manager.m_blockman.LookupBlockIndex(fact->block):nullptr;
    if (!claimed_at || tip.GetAncestor(claimed_at->nHeight)!=claimed_at)
      throw JSONRPCError(RPC_VERIFY_ERROR,"The range has no Gold claim on this branch");
  }
  // The anchor of the draw: the block after the claim, or the claim block itself once the audits open on the
  // report's own block (ClaimAnchorActive, Alex 16 Dec 2026).
  const auto anchor_height=AuditAnchorHeight(rules,claimed_at->nHeight);
  const auto* beacon=anchor_height<=tip.nHeight?tip.GetAncestor(anchor_height):nullptr;
  const auto& budget=*manager.m_options.pgn_candidate_science_budget;
  // Before the beacon exists the ranks are unknown: the draw is read on the claim block's own hash
  // only to report the claim and the bootstrap state.
  const auto open=ReadOpenGoldAudit(view,tip,*claimed_at,beacon?beacon->GetBlockHash():claimed_at->GetBlockHash(),
      history.archive,chain,budget.schedule.archive,budget.signature,batch_member?&member_owner:nullptr);
  if (!open) throw JSONRPCError(RPC_VERIFY_ERROR,"The Gold claim or its recent work is unavailable");
  if (batch_member && open->claim.request==*member_request)
    throw JSONRPCError(RPC_VERIFY_ERROR,"This report is the block's Gold: read its draw without a report");
  const ReportScope scope{ToHash(chain),ToHash(open->claim.request)};
  const uint256 report=batch_member ? *member_report :
      uint256{ReportIdentity(scope,open->claim.proof.count_root,open->claim.proof.scientific_root)};
  const auto& audited_request=batch_member ? *member_request : open->claim.request;
  const auto& audited_owner=batch_member ? member_owner : open->claim.owner;
  UniValue result{UniValue::VOBJ};
  result.pushKV("claim_block",claimed_at->GetBlockHash().GetHex());
  if (AutonomousAuditsActive(rules, claimed_at->nHeight)) result.pushKV("autonomous", true);
  result.pushKV("request_id",audited_request.GetHex());
  result.pushKV("report_id",report.GetHex());
  result.pushKV("owner",HexStr(audited_owner));
  // What a drawn auditor recomputes, read from this node's own policies, never from the miner:
  // the claimed range's integers and the merit target of its counts.
  // The target is the one the claim block was validated with (its parent's), never the tip's: the target
  // moves from block to block (elapsed controller, hourly target), and the counts must match the miner's.
  const auto* claim_parent=claimed_at->pprev?claimed_at->pprev:claimed_at;
  const auto& science=science_of(*claim_parent);
  if(ranges.policy&&science.policy){
    const auto& pool=ranges.policy->Definition();
    const Integer start=TicketRangeStart(pool,range);
    Integer end=start+pool.width;
    if(pool.limit&&end>*pool.limit)end=*pool.limit;
    if(end>start){
      result.pushKV("start",start.convert_to<std::string>());
      result.pushKV("end",end.convert_to<std::string>());
      const auto& evidence=science.policy->Definition().evidence;
      result.pushKV("target_numerator",evidence.target_numerator.template convert_to<std::string>());
      result.pushKV("target_denominator",evidence.target_denominator.template convert_to<std::string>());
    }
  }
  // Once a receipt for this range is in a block, its audit is over: nobody answers or carries it again.
  const bool settled=batch_member
      ? view.GetPgnFact(EarlyReportAuditKey(chain,TicketAuditSubject(*member_request,member_owner))).has_value()
      : view.GetPgnFact(EarlyGoldAuditRangeKey(chain,range)).has_value();
  // One settled report per ticket: the block after the tip refuses this report for good on this branch, so its
  // audit is over too, and no block builder carries its receipt.
  const bool superseded=batch_member && !settled && UniqueTicketsActive(rules,tip.nHeight+1) &&
      TicketRangeTaken(view,chain,range);
  result.pushKV("audited",settled || superseded);
  if (superseded) result.pushKV("superseded",true);
  result.pushKV("bootstrap",open->draw.bootstrap);
  // Solo bootstrap (claims from solo_from_height on): the miner may answer its own Gold, one author twice.
  result.pushKV("solo",open->draw.solo);
  result.pushKV("entries",uint64_t{open->draw.ranked.size()});
  if (beacon) {
    const auto blocks=uint32_t(tip.nHeight-beacon->nHeight);
    result.pushKV("beacon",beacon->GetBlockHash().GetHex());
    result.pushKV("seed",GoldOpenAuditSeed(chain,beacon->GetBlockHash(),audited_request,report).GetHex());
    result.pushKV("window",uint64_t{GoldAuditDrawWindow(blocks,open->draw.rules)});
    UniValue ranked{UniValue::VARR};
    for (size_t rank=0;rank<open->draw.ranked.size()&&rank<open->draw.rules.limit;++rank)
      ranked.push_back(HexStr(open->draw.ranked[rank]));
    result.pushKV("ranked",ranked);
    if (!actor_v.isNull()) {
      const auto bytes=ParseHex(actor_v.get_str());
      if (bytes.empty() || HexStr(bytes)!=actor_v.get_str())
        throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected an exact actor script");
      result.pushKV("drawn",GoldAuditorDrawn(open->draw,CScript{bytes.begin(),bytes.end()},audited_owner,blocks));
    }
  } else {
    result.pushKV("ranked",UniValue{UniValue::VARR});
  }
  return result;
}

RPCMethod getpgngoldauditdraw()
{
 return RPCMethod{"getpgngoldauditdraw","Issuer-free chains: the audit seed and auditor draw of a claimed Gold range, as block validation computes them.",{
  {"range",RPCArg::Type::NUM,RPCArg::Optional::NO,"Claimed Gold range"},
  {"head_hash",RPCArg::Type::STR_HEX,RPCArg::Optional::NO,"Exact active chain tip"},
  {"actor",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Script to test against the draw"},
  {"report",RPCArg::Type::OBJ,RPCArg::Optional::OMITTED,"A report of a block's report batch that is not its Gold "
   "(chains that audit every report)",{
   {"block",RPCArg::Type::STR_HEX,RPCArg::Optional::NO,"Block whose report batch holds the report"},
   {"request_id",RPCArg::Type::STR_HEX,RPCArg::Optional::NO,"The report's request"},
   {"report_id",RPCArg::Type::STR_HEX,RPCArg::Optional::NO,"The report's identity"},
   {"owner",RPCArg::Type::STR_HEX,RPCArg::Optional::NO,"The report's owner, never drawn"}}}},
 RPCResult{RPCResult::Type::OBJ,"","Open audit draw",{
  {RPCResult::Type::STR_HEX,"claim_block","Block carrying the claim"},
  {RPCResult::Type::BOOL,"autonomous",true,"The placing block supplies the opening"},
  {RPCResult::Type::STR_HEX,"request_id","Claimed request"},
  {RPCResult::Type::STR_HEX,"report_id","Claimed report identity"},
  {RPCResult::Type::STR_HEX,"owner","Gold owner, never drawn"},
  {RPCResult::Type::STR,"start",true,"First integer of the claimed range, from this node's range policy"},
  {RPCResult::Type::STR,"end",true,"End of the claimed range (exclusive)"},
  {RPCResult::Type::STR,"target_numerator",true,"Merit target numerator of the audited counts"},
  {RPCResult::Type::STR,"target_denominator",true,"Merit target denominator of the audited counts"},
  {RPCResult::Type::BOOL,"audited","A receipt for this range is already in a block"},
  {RPCResult::Type::BOOL,"superseded",true,"This ticket was settled by another report: this one never will be"},
  {RPCResult::Type::STR_HEX,"beacon",true,"Block after the claim: the audit anchor"},
  {RPCResult::Type::STR_HEX,"seed",true,"Sample seed of every receipt anchored at the beacon"},
  {RPCResult::Type::BOOL,"bootstrap","Fewer than the bootstrap count of distinct non-miner authors"},
  {RPCResult::Type::BOOL,"solo","Bootstrap under the solo rule: the miner may answer, one author may answer twice"},
  {RPCResult::Type::NUM,"window",true,"Ranks an answer in the next block may hold"},
  {RPCResult::Type::NUM,"entries","Drawable entries"},
  {RPCResult::Type::ARR,"ranked","Authors in rank order, up to the ceiling",{{RPCResult::Type::STR_HEX,"script","Author"}}},
  {RPCResult::Type::BOOL,"drawn",true,"The actor may answer in the next block"}}},RPCExamples{""},
 [](const RPCMethod&,const JSONRPCRequest& request)->UniValue{
  using namespace compact_gold_audit;
  auto& manager=EnsureAnyChainman(request.context);LOCK(cs_main);RequireNative(manager);
  const auto& chain=manager.GetConsensus().hashGenesisBlock;
  const auto& tip=Tip(manager);
  const auto rules=GoldChainRulesFor(chain);
  if (!NativeArchiveFreeGold(chain) || !OpenGoldAudits(rules))
    throw JSONRPCError(RPC_MISC_ERROR,"This chain enrolls its auditors");
  if (request.params[1].get_str()!=tip.GetBlockHash().GetHex())
    throw JSONRPCError(RPC_VERIFY_ERROR,"The accepted tip changed");
  const auto history=ReadOwnHistory(manager);
  const auto& view=manager.ActiveChainstate().CoinsTip();
  const auto& budget=*manager.m_options.pgn_candidate_science_budget;
  const auto ranges=ReadChainRangePolicy(view,tip,history.archive,budget.schedule.archive,budget.policy);
  const auto science_of=[&](const CBlockIndex& parent){
    return ReadChainSciencePolicy(view,parent,history.archive,budget.schedule.archive,budget.policy,
        &budget.schedule,&budget.signature,ReplayCacheStorage::MemoryOnly,&tip);
  };
  return PgnAuditDrawOf(manager,history,ranges,science_of,request.params[0],request.params[2],request.params[3]);
 }};
}

RPCMethod getpgngoldauditdraws()
{
 return RPCMethod{"getpgngoldauditdraws","Issuer-free chains: several audit draws of one tip in one call, each as getpgngoldauditdraw "
   "reads it; the chain's history and policies are read once.",{
  {"head_hash",RPCArg::Type::STR_HEX,RPCArg::Optional::NO,"Exact active chain tip"},
  {"draws",RPCArg::Type::ARR,RPCArg::Optional::NO,"At most 256 draws",{
   {"draw",RPCArg::Type::OBJ,RPCArg::Optional::OMITTED,"The arguments of getpgngoldauditdraw",{
    {"range",RPCArg::Type::NUM,RPCArg::Optional::NO,"Claimed Gold range"},
    {"actor",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Script to test against the draw"},
    {"report",RPCArg::Type::OBJ,RPCArg::Optional::OMITTED,"A report of a block's report batch that is not its Gold",{
     {"block",RPCArg::Type::STR_HEX,RPCArg::Optional::NO,"Block whose report batch holds the report"},
     {"request_id",RPCArg::Type::STR_HEX,RPCArg::Optional::NO,"The report's request"},
     {"report_id",RPCArg::Type::STR_HEX,RPCArg::Optional::NO,"The report's identity"},
     {"owner",RPCArg::Type::STR_HEX,RPCArg::Optional::NO,"The report's owner, never drawn"}}}}}}}},
 RPCResult{RPCResult::Type::ANY,"","One entry per draw, in order: the getpgngoldauditdraw result, or {\"error\": message}"},
 RPCExamples{""},
 [](const RPCMethod&,const JSONRPCRequest& request)->UniValue{
  using namespace compact_gold_audit;
  auto& manager=EnsureAnyChainman(request.context);LOCK(cs_main);RequireNative(manager);
  const auto& chain=manager.GetConsensus().hashGenesisBlock;
  const auto& tip=Tip(manager);
  const auto rules=GoldChainRulesFor(chain);
  if (!NativeArchiveFreeGold(chain) || !OpenGoldAudits(rules))
    throw JSONRPCError(RPC_MISC_ERROR,"This chain enrolls its auditors");
  if (request.params[0].get_str()!=tip.GetBlockHash().GetHex())
    throw JSONRPCError(RPC_VERIFY_ERROR,"The accepted tip changed");
  const auto& draws=request.params[1].get_array();
  if (draws.size()>256) throw JSONRPCError(RPC_INVALID_PARAMETER,"At most 256 draws");
  const auto history=ReadOwnHistory(manager);
  const auto& view=manager.ActiveChainstate().CoinsTip();
  const auto& budget=*manager.m_options.pgn_candidate_science_budget;
  const auto ranges=ReadChainRangePolicy(view,tip,history.archive,budget.schedule.archive,budget.policy);
  const auto read_science=[&](const CBlockIndex& parent){
    return ReadChainSciencePolicy(view,parent,history.archive,budget.schedule.archive,budget.policy,
        &budget.schedule,&budget.signature,ReplayCacheStorage::MemoryOnly,&tip);
  };
  std::map<const CBlockIndex*,std::decay_t<decltype(read_science(tip))>> sciences;
  const auto science_of=[&](const CBlockIndex& parent)->const auto&{
    auto found=sciences.find(&parent);
    if (found==sciences.end()) found=sciences.emplace(&parent,read_science(parent)).first;
    return found->second;
  };
  UniValue out{UniValue::VARR};
  for (const auto& draw:draws.getValues()) {
    try {
      if (!draw.isObject()) throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected a draw object");
      out.push_back(PgnAuditDrawOf(manager,history,ranges,science_of,draw["range"],draw["actor"],draw["report"]));
    } catch (const UniValue& error) {
      UniValue failed{UniValue::VOBJ};
      const auto& message=error.find_value("message");
      failed.pushKV("error",message.isStr()?message.get_str():"draw unavailable");
      out.push_back(failed);
    } catch (const std::exception& error) {
      UniValue failed{UniValue::VOBJ};
      failed.pushKV("error",error.what());
      out.push_back(failed);
    }
  }
  return out;
 }};
}

// What a block paid without a claim: the Gold and the rosettes the chain owed on its parent (pgn/due_payments.h).
RPCMethod getpgnduepayments()
{
 return RPCMethod{"getpgnduepayments","What the chain owed when this block was made, and this block paid: reports audited just before it.",{
  {"block_hash",RPCArg::Type::STR_HEX,RPCArg::Optional::NO,"A block of the active chain"}},
 RPCResult{RPCResult::Type::ARR,"","The Gold first when this block pays one that was owed, then the rosettes",{{RPCResult::Type::OBJ,"","",{
  {RPCResult::Type::STR,"award","gold, silver, bronze or red"},{RPCResult::Type::STR_HEX,"request_id","The report's request"},
  {RPCResult::Type::STR_HEX,"owner","The report's owner, paid by this block"},{RPCResult::Type::STR,"lower_prime","Lower prime"},
  {RPCResult::Type::STR,"gap","Gap"}}}}},RPCExamples{""},
 [](const RPCMethod&,const JSONRPCRequest& request)->UniValue{
  auto& manager=EnsureAnyChainman(request.context);LOCK(cs_main);RequireNative(manager);
  const auto text=request.params[0].get_str();const auto hash=uint256::FromHex(text);
  const auto* block=hash&&hash->GetHex()==text?manager.m_blockman.LookupBlockIndex(*hash):nullptr;
  if(!block||!manager.ActiveChain().Contains(*block))throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected a block of the active chain");
  UniValue rows{UniValue::VARR};
  const auto due=PaidWithoutClaim(manager,*block);
  if(!due)throw JSONRPCError(RPC_MISC_ERROR,"The history of this block is unavailable");
  const auto add=[&](const char* award,const uint256& id,const CScript& owner,const Integer& lower,const Integer& gap){
   UniValue row{UniValue::VOBJ};row.pushKV("award",award);row.pushKV("request_id",id.GetHex());row.pushKV("owner",HexStr(owner));
   row.pushKV("lower_prime",lower.convert_to<std::string>());row.pushKV("gap",gap.convert_to<std::string>());rows.push_back(std::move(row));
  };
  if(due->gold)add("gold",due->gold->request,due->gold->owner,due->gold->lower,due->gold->gap);
  for(const auto& row:due->rosettes)
   add(std::array{"silver","bronze","red"}.at(size_t(row.owed.claim.tier)),row.owed.request,row.owed.claim.recipient,row.lower,row.gap);
  return rows;
 }};
}

// The draw of a finished report that is not in a block yet (Alex, 16 Dec 2026: "les audits deviennent
// affectables dès que la ligne est orange"). The anchor is this tip: block validation recomputes the same draw
// once the report is placed, at most prior_anchor_reach blocks above it (PriorAnchorAllowed).
RPCMethod getpgngoldpriordraw()
{
 return RPCMethod{"getpgngoldpriordraw","Issuer-free chains: the audit draw of a finished report before its block, anchored at this tip.",{
  {"range",RPCArg::Type::NUM,RPCArg::Optional::NO,"The report's range"},
  {"head_hash",RPCArg::Type::STR_HEX,RPCArg::Optional::NO,"Exact active chain tip: the anchor"},
  {"request_id",RPCArg::Type::STR_HEX,RPCArg::Optional::NO,"The report's request"},
  {"report_id",RPCArg::Type::STR_HEX,RPCArg::Optional::NO,"The report's identity"},
  {"owner",RPCArg::Type::STR_HEX,RPCArg::Optional::NO,"The report's owner, never drawn"}},
 RPCResult{RPCResult::Type::OBJ,"","Prior audit draw",{
  {RPCResult::Type::BOOL,"autonomous","Always true"},
  {RPCResult::Type::BOOL,"prior","Always true: the report is not in a block yet"},
  {RPCResult::Type::STR_HEX,"request_id","Request"},
  {RPCResult::Type::STR_HEX,"report_id","Report identity"},
  {RPCResult::Type::STR_HEX,"owner","Owner, never drawn"},
  {RPCResult::Type::STR,"start",true,"First integer of the range"},
  {RPCResult::Type::STR,"end",true,"End of the range (exclusive)"},
  {RPCResult::Type::STR,"target_numerator",true,"Merit target numerator"},
  {RPCResult::Type::STR,"target_denominator",true,"Merit target denominator"},
  {RPCResult::Type::BOOL,"audited","Already settled on this branch"},
  {RPCResult::Type::STR_HEX,"beacon","The anchor: this tip"},
  {RPCResult::Type::STR_HEX,"seed","Sample seed"},
  {RPCResult::Type::BOOL,"bootstrap","Bootstrap"},
  {RPCResult::Type::BOOL,"solo","Solo bootstrap"},
  {RPCResult::Type::NUM,"window","Ranks that may answer"},
  {RPCResult::Type::NUM,"entries","Drawable entries"},
  {RPCResult::Type::ARR,"ranked","Authors in rank order",{{RPCResult::Type::STR_HEX,"script","Author"}}}}},RPCExamples{""},
 [](const RPCMethod&,const JSONRPCRequest& request)->UniValue{
  using namespace compact_gold_audit;
  auto& manager=EnsureAnyChainman(request.context);LOCK(cs_main);RequireNative(manager);
  const auto& chain=manager.GetConsensus().hashGenesisBlock;
  const auto& tip=Tip(manager);
  const auto rules=GoldChainRulesFor(chain);
  if (!NativeArchiveFreeGold(chain) || !OpenGoldAudits(rules) || rules.prior_anchor_from<=0 ||
      tip.nHeight+1<rules.prior_anchor_from)
    throw JSONRPCError(RPC_MISC_ERROR,"This chain audits a report only once it is in a block");
  if (request.params[1].get_str()!=tip.GetBlockHash().GetHex())
    throw JSONRPCError(RPC_VERIFY_ERROR,"The accepted tip changed");
  const auto range=request.params[0].getInt<uint64_t>();
  const auto exact_hash=[](const UniValue& value,const char* what){
    const auto text=value.get_str();
    const auto hash=uint256::FromHex(text);
    if (!hash || hash->GetHex()!=text) throw JSONRPCError(RPC_INVALID_PARAMETER,what);
    return *hash;
  };
  const auto audited_request=exact_hash(request.params[2],"Expected an exact report request");
  const auto report=exact_hash(request.params[3],"Expected an exact report identity");
  const auto owner_bytes=ParseHex(request.params[4].get_str());
  if (owner_bytes.empty() || HexStr(owner_bytes)!=request.params[4].get_str())
    throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected an exact report owner script");
  const CScript owner{owner_bytes.begin(),owner_bytes.end()};
  const auto& view=manager.ActiveChainstate().CoinsTip();
  const auto history=ReadOwnHistory(manager);
  const auto& budget=*manager.m_options.pgn_candidate_science_budget;
  const auto draw=ReadPriorGoldDraw(view,tip,history.archive,chain,budget.schedule.archive,budget.signature,owner,
                                    tip.nHeight+1);
  if (!draw) throw JSONRPCError(RPC_VERIFY_ERROR,"The recent Gold work is unavailable");
  UniValue result{UniValue::VOBJ};
  result.pushKV("autonomous",true);
  result.pushKV("prior",true);
  result.pushKV("request_id",audited_request.GetHex());
  result.pushKV("report_id",report.GetHex());
  result.pushKV("owner",HexStr(owner));
  const auto ranges=ReadChainRangePolicy(view,tip,history.archive,budget.schedule.archive,budget.policy);
  const auto science=ReadChainSciencePolicy(view,tip,history.archive,budget.schedule.archive,budget.policy,
      &budget.schedule,&budget.signature,ReplayCacheStorage::MemoryOnly,&tip);
  if(ranges.policy&&science.policy){
    const auto& pool=ranges.policy->Definition();
    const Integer start=TicketRangeStart(pool,range);
    Integer end=start+pool.width;
    if(pool.limit&&end>*pool.limit)end=*pool.limit;
    if(end>start){
      result.pushKV("start",start.convert_to<std::string>());
      result.pushKV("end",end.convert_to<std::string>());
      const auto& evidence=science.policy->Definition().evidence;
      result.pushKV("target_numerator",evidence.target_numerator.convert_to<std::string>());
      result.pushKV("target_denominator",evidence.target_denominator.convert_to<std::string>());
    }
  }
  const bool settled=view.GetPgnFact(EarlyReportAuditKey(chain,TicketAuditSubject(audited_request,owner))).has_value() ||
      view.GetPgnFact(EarlyGoldAuditRequestKey(chain,audited_request)).has_value();
  result.pushKV("audited",settled);
  result.pushKV("beacon",tip.GetBlockHash().GetHex());
  result.pushKV("seed",GoldOpenAuditSeed(chain,tip.GetBlockHash(),audited_request,report).GetHex());
  result.pushKV("bootstrap",draw->bootstrap);
  result.pushKV("solo",draw->solo);
  result.pushKV("window",uint64_t{GoldAuditDrawWindow(0,draw->rules)});
  result.pushKV("entries",uint64_t{draw->ranked.size()});
  UniValue ranked{UniValue::VARR};
  for (size_t rank=0;rank<draw->ranked.size()&&rank<draw->rules.limit;++rank) ranked.push_back(HexStr(draw->ranked[rank]));
  result.pushKV("ranked",ranked);
  return result;
 }};
}

// Read only: the deposits a block built on this tip may include, judged by the code that validates the block.
RPCMethod checkpgnreportdeposits()
{
    return RPCMethod{
        "checkpgnreportdeposits", "Which signed report deposits a block built on this tip may include.", {
            {"head_hash", RPCArg::Type::STR_HEX, RPCArg::Optional::NO, "Exact accepted chain tip"},
            {"deposits", RPCArg::Type::ARR, RPCArg::Optional::NO, "Canonical A2 deposit scripts", {
                {"deposit", RPCArg::Type::STR_HEX, RPCArg::Optional::OMITTED, "One deposit"}}}},
        RPCResult{RPCResult::Type::OBJ, "", "Admission on this branch", {
            {RPCResult::Type::STR_HEX, "head_hash", "Accepted tip"},
            {RPCResult::Type::NUM, "height", "Height of the next block"},
            {RPCResult::Type::ARR, "deposits", "One verdict per deposit, in the order given", {
                {RPCResult::Type::OBJ, "", "", {
                    {RPCResult::Type::BOOL, "assigned", "Valid deposit of a ticket still open to its owner"},
                    {RPCResult::Type::BOOL, "included", "This ticket is already in a block of this branch"}}}}}}},
        RPCExamples{""}, [](const RPCMethod&, const JSONRPCRequest& request) -> UniValue {
            using namespace compact_gold_audit;
            auto& manager = EnsureAnyChainman(request.context);
            LOCK(cs_main);
            RequireNative(manager);
            const auto& chain = manager.GetConsensus().hashGenesisBlock;
            const auto& tip = Tip(manager);
            const auto rules = GoldChainRulesFor(chain);
            if (!NativeArchiveFreeGold(chain) || !AutonomousAuditsActive(rules, tip.nHeight + 1))
                throw JSONRPCError(RPC_MISC_ERROR, "Reports carry no deposit at this height");
            if (request.params[0].get_str() != tip.GetBlockHash().GetHex())
                throw JSONRPCError(RPC_VERIFY_ERROR, "The accepted tip changed");
            const auto& deposits = request.params[1].get_array();
            if (deposits.size() > (size_t{1} << MaximumReportPath))
                throw JSONRPCError(RPC_INVALID_PARAMETER, "Too many report deposits");
            const auto& view = manager.ActiveChainstate().CoinsTip();
            const auto history = ReadOwnHistory(manager);
            const auto& budget = *manager.m_options.pgn_candidate_science_budget;
            const auto ranges = ReadChainRangePolicy(view, tip, history.archive, budget.schedule.archive, budget.policy);
            if (!ranges.policy) throw JSONRPCError(RPC_MISC_ERROR, "Native range policy is unavailable");
            const WireBudget wire{budget.maximum_payload_bytes, budget.maximum_coinbase_outputs, budget.signature};
            GoldPlanCache plans;
            UniValue verdicts{UniValue::VARR};
            for (const auto& value : deposits.getValues()) {
                const auto script = ReadNativeGoldScript(value, budget.maximum_script_bytes);
                const auto deposit = script ? ReadAutonomousDeposit(CTxOut{0, *script}, wire,
                    PayableGapsKnown(rules, NextHeaderTime(tip))) : std::nullopt;
                const auto* const report = deposit ? &deposit->report : nullptr;
                UniValue verdict{UniValue::VOBJ};
                verdict.pushKV("assigned", report && VerifyAutonomousReportSignature(chain, *report, budget.signature) &&
                    AutonomousReportAssigned(view, tip, history.archive, rules, *ranges.policy, budget, plans, *report) &&
                    PayableGapsAdmitted(rules, ranges.policy->Definition(), *deposit));
                verdict.pushKV("included", report && AutonomousTicketIncluded(view, chain, *report));
                verdicts.push_back(std::move(verdict));
            }
            UniValue result{UniValue::VOBJ};
            result.pushKV("head_hash", tip.GetBlockHash().GetHex());
            result.pushKV("height", tip.nHeight + 1);
            result.pushKV("deposits", std::move(verdicts));
            return result;
        }
    };
}

RPCMethod getpgnleaseauthorities()
{
    return RPCMethod{
        "getpgnleaseauthorities", "Read candidate Work signing scripts from independently audited native reports.",
        {{"head_hash", RPCArg::Type::STR_HEX, RPCArg::Optional::NO, "Exact accepted chain tip"}},
        RPCResult{RPCResult::Type::OBJ, "", "Authority candidates at this head", {
            {RPCResult::Type::STR_HEX, "genesis", "Native chain"},
            {RPCResult::Type::STR_HEX, "head_hash", "Accepted tip"},
            {RPCResult::Type::ARR, "issuers", "Canonical signing scripts", {
                {RPCResult::Type::STR_HEX, "script", "Accepted independent audit signing script"}}}}},
        RPCExamples{""}, [](const RPCMethod&, const JSONRPCRequest& request) -> UniValue {
            auto& manager = EnsureAnyChainman(request.context);
            LOCK(cs_main);
            RequireNative(manager);
            const auto& chain = manager.GetConsensus().hashGenesisBlock;
            const auto& tip = Tip(manager);
            if (!NativeArchiveFreeGold(chain)) throw JSONRPCError(RPC_MISC_ERROR, "Gold lease authority is unavailable");
            if (request.params[0].get_str() != tip.GetBlockHash().GetHex())
                throw JSONRPCError(RPC_VERIFY_ERROR, "The accepted tip changed");
            const auto history=ReadOwnHistory(manager);
            const auto& budget=*manager.m_options.pgn_candidate_science_budget;
            const auto roster=ReadGoldLeaseAuthorities(manager.ActiveChainstate().CoinsTip(),tip,history.archive,
                budget.policy,budget.schedule,budget.signature);
            if (!roster) throw JSONRPCError(RPC_MISC_ERROR, "Authenticated audit history held");
            UniValue result{UniValue::VOBJ};
            UniValue issuers{UniValue::VARR};
            for (const auto& script : *roster) issuers.push_back(HexStr(script));
            result.pushKV("genesis", chain.GetHex());
            result.pushKV("head_hash", tip.GetBlockHash().GetHex());
            result.pushKV("issuers", std::move(issuers));
            return result;
        }
    };
}

RPCMethod pgnverifyepochlease()
{
    return RPCMethod{
        "pgnverifyepochlease", "Check a lease proof against a supplied candidate epoch without activating that epoch.", {
            {"epoch", RPCArg::Type::STR_HEX, RPCArg::Optional::NO, "Proposed epoch descriptor"},
            {"ordinal", RPCArg::Type::NUM, RPCArg::Optional::NO, "Exact logical ordinal"},
            {"owner", RPCArg::Type::STR_HEX, RPCArg::Optional::NO, "Owner script"},
            {"lease", RPCArg::Type::STR_HEX, RPCArg::Optional::NO, "Epoch-scoped native lease proof"}},
        RPCResult{RPCResult::Type::OBJ, "", "Proof verification", {
            {RPCResult::Type::STR_HEX, "epoch", "Exact descriptor identity"},
            {RPCResult::Type::STR_HEX, "request_id", "Existing native request identity"},
            {RPCResult::Type::STR, "range", "Existing numeric range"}}},
        RPCExamples{""}, [](const RPCMethod&, const JSONRPCRequest& request) -> UniValue {
            using namespace compact_gold_audit;
            auto& manager = EnsureAnyChainman(request.context);
            LOCK(cs_main);
            RequireNative(manager);
            const auto& chain = manager.GetConsensus().hashGenesisBlock;
            const auto& tip = Tip(manager);
            if (!NativeArchiveFreeGold(chain)) throw JSONRPCError(RPC_MISC_ERROR, "Gold lease epoch is unavailable");
            const auto& budget = *manager.m_options.pgn_candidate_science_budget;
            const auto descriptor = ReadNativeGoldScript(request.params[0], MAX_BLOCK_WEIGHT / WITNESS_SCALE_FACTOR);
            const auto owner = ReadNativeGoldScript(request.params[2], budget.signature.script_bytes);
            const auto wire = ReadNativeGoldScript(request.params[3], GoldClaimLeaseOverhead + budget.signature.script_bytes + budget.signature.signature_bytes);
            if (!descriptor || !owner || !wire) throw JSONRPCError(RPC_INVALID_PARAMETER, "Invalid epoch lease encoding");
            const auto epoch = ReadGoldLeaseEpoch(*descriptor, descriptor->size(), budget.signature);
            if (!epoch || epoch->chain != chain || epoch->checkpoint != tip.GetBlockHash())
                throw JSONRPCError(RPC_VERIFY_ERROR, "The proposed epoch is outside the accepted head");
            GoldClaimLease lease;
            try {
                DataStream stream{std::as_bytes(std::span{*wire})};
                lease = ReadGoldClaimLease(stream, budget.signature);
                if (!stream.empty()) throw JSONRPCError(RPC_INVALID_PARAMETER, "Trailing lease data");
            } catch (const std::ios_base::failure&) {
                throw JSONRPCError(RPC_INVALID_PARAMETER, "Invalid lease proof");
            }
            const auto& view = manager.ActiveChainstate().CoinsTip();
            const auto history = ReadOwnHistory(manager);
            const auto policy = ReadChainRangePolicy(view, tip, history.archive, budget.schedule.archive, budget.policy);
            if (!policy.policy || policy.policy->Definition().slots > std::numeric_limits<uint64_t>::max())
                throw JSONRPCError(RPC_MISC_ERROR, "Native range policy is unavailable");
            GoldPlanCache plans;
            const auto* plan = ReadGoldPlanAt(view, tip, tip, history.archive, budget.schedule.archive, *policy.policy,
                                              budget.signature, plans);
            const auto ordinal = request.params[1].getInt<uint64_t>();
            const auto assignment = plan ? VerifyGoldEpochLease(*epoch, *plan, ordinal, *owner, lease,
                policy.policy->Definition().slots.convert_to<uint64_t>(), budget.signature) : std::nullopt;
            if (!assignment) throw JSONRPCError(RPC_VERIFY_ERROR, "The native epoch lease proof was rejected");
            UniValue result{UniValue::VOBJ};
            result.pushKV("epoch", epoch->identity.GetHex());
            result.pushKV("request_id", assignment->request.GetHex());
            result.pushKV("range", std::to_string(assignment->range));
            return result;
        }
    };
}

RPCMethod getpgnauditstate(){
 return RPCMethod{"getpgnauditstate","Read authenticated audit progress; audited sampling is not by itself an exact gap certificate or monetary payment.",{{"offset",RPCArg::Type::NUM,RPCArg::Default{0},"First report in current branch order"},{"limit",RPCArg::Type::NUM,RPCArg::Default{100},"Page size, 1 through 100"},{"request_id",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Exact report request lookup"},{"request_ids",RPCArg::Type::ARR,RPCArg::Optional::OMITTED,"Batch of 1 through 100 exact report requests; cannot combine with request_id",{{"request_id",RPCArg::Type::STR_HEX,RPCArg::Optional::NO,"Canonical report request"}}},{"head_hash",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Require this exact accepted head for the entire lookup"}},
 RPCResult{RPCResult::Type::ARR,"","Audit progress",{{RPCResult::Type::OBJ,"","Report",{
  {RPCResult::Type::STR_HEX,"request_id","Owner request"},{RPCResult::Type::BOOL,"audited","Both sampled audits agree"},
  {RPCResult::Type::STR_HEX,"details_root",true,"Merkle root of committed larger gaps after report disclosure"},
  {RPCResult::Type::STR,"report_kind",true,"ticket: an audited report of a batch that is not a Gold (chains that audit every report)"},
  {RPCResult::Type::STR_HEX,"ticket_request",true,"The ticket's own request, for a report_kind ticket (request_id is then its audit key)"},
  {RPCResult::Type::STR_HEX,"certified_report",true,"Exact early report identity included in the accepted Gold chain"},
  {RPCResult::Type::STR_HEX,"challenge_anchor",true,"Original early audit challenge anchor"},
  {RPCResult::Type::STR_HEX,"certified_owner",true,"Signing script of the early report owner"},
  {RPCResult::Type::STR_HEX,"settlement_block",true,"Gold block confirming the early audit report"},
  {RPCResult::Type::NUM,"ticket_target_q16",true,"The target of the start of its ticket /65536, which judges all its gaps"},
  {RPCResult::Type::NUM,"ticket_target_height",true,"The block that carries this target"},
  {RPCResult::Type::OBJ,"public_attribution",true,"Bounded self-declared label from the root-verified disclosed owner report; not a unique identity",{
   {RPCResult::Type::STR,"schema","PGN_PUBLIC_ATTRIBUTION_V1"},{RPCResult::Type::STR,"name","Public label; clients enforce their display policy"}}},
  {RPCResult::Type::ARR,"jobs","Assigned tasks",{{RPCResult::Type::OBJ,"","Audit",{
   {RPCResult::Type::NUM,"slot","Slot"},{RPCResult::Type::NUM,"attempt","Attempt"},{RPCResult::Type::STR_HEX,"actor","Signing script"},
   {RPCResult::Type::STR_HEX,"commitment",true,"Public auditor result digest after commitment; no counts or nonce"},
   {RPCResult::Type::NUM,"deadline",true,"Legacy commitment deadline height"},{RPCResult::Type::STR,"deadline_clock","ledger_height or median_chain_time"},{RPCResult::Type::NUM,"issued_time",true,"Assignment chain time"},{RPCResult::Type::NUM,"deadline_time",true,"Commitment deadline chain time"},{RPCResult::Type::BOOL,"expired","Whether an uncommitted assignment can be reassigned"},{RPCResult::Type::STR,"state","Assigned, committed, passed or failed"}}}}}}}}},RPCExamples{""},
 [](const RPCMethod&,const JSONRPCRequest& request)->UniValue{
  auto& manager=EnsureAnyChainman(request.context);LOCK(cs_main);RequireNative(manager);auto& tip=Tip(manager);
  if(!request.params[4].isNull()){
   const auto text=request.params[4].get_str();
   const auto expected=uint256::FromHex(text);
   if(!expected||expected->IsNull()||expected->GetHex()!=text)
    throw JSONRPCError(RPC_INVALID_PARAMETER,"Canonical audit head hash required");
   if(*expected!=tip.GetBlockHash())throw JSONRPCError(RPC_VERIFY_ERROR,"Audit lookup head changed");
  }
  const auto history=ReadOwnHistory(manager);
  const auto ledger=ReadRpcAuditLedger(manager,history,tip);if(!ledger)throw JSONRPCError(RPC_MISC_ERROR,"Authenticated audit history held");
  const auto offset=request.params[0].isNull()?0:request.params[0].getInt<int64_t>(),limit=request.params[1].isNull()?100:request.params[1].getInt<int64_t>();if(offset<0||limit<1||limit>100)throw JSONRPCError(RPC_INVALID_PARAMETER,"Bounded audit page required");
  std::optional<uint256> selected;if(!request.params[2].isNull()){const auto text=request.params[2].get_str();selected=uint256::FromHex(text);if(!selected||selected->IsNull()||selected->GetHex()!=text)throw JSONRPCError(RPC_INVALID_PARAMETER,"Canonical report lookup required");}
  std::optional<std::set<uint256>> selected_batch;
  if(!request.params[3].isNull()){
   if(selected)throw JSONRPCError(RPC_INVALID_PARAMETER,"Choose a single request or a batch, not both");
   const auto& inputs=request.params[3].get_array();if(inputs.empty()||inputs.size()>100)throw JSONRPCError(RPC_INVALID_PARAMETER,"Audit batch must contain 1 through 100 requests");
   selected_batch.emplace();for(const auto& entry:inputs.getValues()){
    if(!entry.isStr())throw JSONRPCError(RPC_INVALID_PARAMETER,"Canonical report lookup required");
    const auto text=entry.get_str();const auto id=uint256::FromHex(text);
    if(!id||id->IsNull()||id->GetHex()!=text||!selected_batch->insert(*id).second)throw JSONRPCError(RPC_INVALID_PARAMETER,"Canonical distinct report requests required");
   }
  }
  int64_t index=0,taken=0;
  UniValue out{UniValue::VARR};
  const auto append=[&](const auto& entry) {
   if (index++<offset) return true;
   const auto& [id,report]=entry;
   ++taken;
   UniValue row{UniValue::VOBJ};row.pushKV("request_id",id.GetHex());row.pushKV("audited",NativeAuditReportQualified(*ledger,report));row.pushKV("audit_operator_assurance",NativeAuditOperatorAssurance(*ledger,report));
   // A ticket without a Gold is kept under its audit fact key, never under its request (native_early_gold_accepted_history.h).
   const bool ticket=report.compact_gold_proof && id!=report.report.commitment.request;
   if (ticket) {
       row.pushKV("report_kind","ticket");
       row.pushKV("ticket_request",report.report.commitment.request.GetHex());
   }
   if (report.ticket_start) {
       const auto* judged=tip.GetAncestor(*report.ticket_start+1);
       if (judged) {
           row.pushKV("ticket_target_q16",uint64_t(judged->nBits));
           row.pushKV("ticket_target_height",judged->nHeight);
       }
   }
   if (report.compact_gold_proof && report.jobs[0] && report.jobs[1] &&
       report.jobs[0]->passed_height==report.report.height && report.jobs[1]->passed_height==report.report.height) {
       const auto key=ticket ? id : compact_gold_audit::EarlyGoldAuditRequestKey(manager.GetConsensus().hashGenesisBlock,id);
       const auto fact=manager.ActiveChainstate().CoinsTip().GetPgnFact(key);
       if (fact && fact->work==report.report.commitment.root && fact->block==report.report.block) {
           row.pushKV("certified_report",fact->work.GetHex());
           row.pushKV("challenge_anchor",report.report.commitment.parent.GetHex());
           row.pushKV("certified_owner",HexStr(report.owner));
           row.pushKV("settlement_block",fact->block.GetHex());
       }
   }
   if(const auto label=DisclosedPublicAttribution(report.owner_reveal,report.report.commitment.root.GetHex(),[](std::string_view raw){return HexStr(AuditSha(Bytes{raw.begin(),raw.end()}));}))row.pushKV("public_attribution",*label);if(report.details_root)row.pushKV("details_root",HexStr(*report.details_root));UniValue jobs{UniValue::VARR};
   for(size_t slot=0;slot<2;++slot){if(!report.jobs[slot])continue;const auto& job=*report.jobs[slot];UniValue item{UniValue::VOBJ};item.pushKV("slot",uint64_t(slot));item.pushKV("attempt",uint64_t(job.attempt));item.pushKV("actor",HexStr(job.actor));item.pushKV("actor_policy_accepted",NativeAuditActorAllowed(*ledger,report,job.actor,uint8_t(slot),tip.nHeight));if(const auto commitment=RpcAuditCommitment(job))item.pushKV("commitment",std::string(*commitment));if(job.time_lease){item.pushKV("deadline_clock","median_chain_time");item.pushKV("issued_time",job.time_lease->issued);item.pushKV("deadline_time",job.time_lease->deadline);}else{item.pushKV("deadline_clock","ledger_height");item.pushKV("deadline",job.deadline);}item.pushKV("expired",job.stage==NativeAuditJob::Assigned&&NativeAuditAssignmentExpired(job,tip.nHeight,tip.GetMedianTimePast()));item.pushKV("state",job.stage==NativeAuditJob::Assigned?"assigned":job.stage==NativeAuditJob::Committed?"committed":job.stage==NativeAuditJob::Passed?"passed":"failed");item.pushKV("issued",job.issued);if(job.passed_height>0)item.pushKV("passed_height",job.passed_height);item.pushKV("ranges",RpcAuditRanges(report,job,slot,tip));jobs.push_back(item);}row.pushKV("jobs",jobs);out.push_back(row);
   return taken<limit;
  };
  const auto append_selected=[&](const uint256& id) {
   const auto entry=ledger->find(id);
   return entry==ledger->end() || append(*entry);
  };
  if (selected) {
   append_selected(*selected);
  } else if (selected_batch) {
   // The request set and ledger have the same order. Skipping missing keys
   // before counting offset reproduces the unfiltered scan's page semantics.
   for (const auto& id:*selected_batch) if (!append_selected(id)) break;
  } else {
   for (const auto& entry:*ledger) if (!append(entry)) break;
  }
  return out;
 }};
}

RPCMethod getpgncoverage(){
 return RPCMethod{"getpgncoverage","Read exact active-chain scientific coverage. Random ticket identifiers are not range order; no work or reward is issued.",{},
 RPCResult{RPCResult::Type::OBJ,"","Qualified range coverage",{
  {RPCResult::Type::STR_HEX,"genesis","Authenticated native genesis"},
  {RPCResult::Type::STR_HEX,"bestblockhash","Exact active branch anchor"},
  {RPCResult::Type::NUM,"height","Anchor height"},
  {RPCResult::Type::STR,"origin","Scientific project origin"},
  {RPCResult::Type::STR,"range_width","Fixed scientific range width"},
  {RPCResult::Type::STR,"contiguous_end","Exclusive upper bound without a missing validated range"},
  {RPCResult::Type::STR,"first_missing_index","Zero-based scientific range index, not ticket ID"},
  {RPCResult::Type::STR,"first_missing_end","Exclusive end of the first missing range"},
  {RPCResult::Type::NUM,"validated_ranges","Unique qualified ranges, including beyond the first hole"},
  {RPCResult::Type::STR,"last_validated_end",true,"Exclusive end of the furthest qualified range; absent if none"}
 }},RPCExamples{""},
 [](const RPCMethod&,const JSONRPCRequest& request)->UniValue{
  auto& manager=EnsureAnyChainman(request.context);LOCK(cs_main);RequireNative(manager);
  auto& active=manager.ActiveChainstate();const auto& tip=Tip(manager);
  const auto history=ReadOwnHistory(manager);
  const auto& budget=*manager.m_options.pgn_candidate_science_budget;
  const auto policy=ReadChainRangePolicy(active.CoinsTip(),tip,history.archive,budget.schedule.archive,budget.policy);
  if(!policy.policy)throw JSONRPCError(RPC_MISC_ERROR,"Authenticated range policy unavailable; no invented coverage");
  const auto ledger=ReadRpcAuditLedger(manager,history,tip);
  if(!ledger)throw JSONRPCError(RPC_MISC_ERROR,"Authenticated audit history unavailable; no zero fallback");
  std::vector<std::pair<Integer,Integer>> qualified;
  qualified.reserve(ledger->size());
  for(const auto& [id,report]:*ledger){
   if(NativeAuditReportQualified(*ledger,report))
    qualified.emplace_back(report.range.start,report.range.start+report.range.length);
  }
  const auto& definition=policy.policy->Definition();
  const auto coverage=BuildValidatedRangeCoverage(TicketGridOrigin(definition),definition.width,qualified);
  if(!coverage)throw JSONRPCError(RPC_MISC_ERROR,"Qualified ranges do not match the authenticated scientific grid");
  const Integer missing_end=coverage->contiguous_end+coverage->width;
  UniValue out{UniValue::VOBJ};
  out.pushKV("genesis",manager.GetConsensus().hashGenesisBlock.GetHex());
  out.pushKV("bestblockhash",tip.GetBlockHash().GetHex());out.pushKV("height",tip.nHeight);
  out.pushKV("origin",coverage->origin.convert_to<std::string>());
  out.pushKV("range_width",coverage->width.convert_to<std::string>());
  out.pushKV("contiguous_end",coverage->contiguous_end.convert_to<std::string>());
  out.pushKV("first_missing_index",coverage->first_missing_index.convert_to<std::string>());
  out.pushKV("first_missing_end",missing_end.convert_to<std::string>());
  out.pushKV("validated_ranges",coverage->validated_ranges);
  if(coverage->last_validated_end)out.pushKV("last_validated_end",coverage->last_validated_end->convert_to<std::string>());
  return out;
 }};
}


RPCMethod getpgnauditactivity(){
 return RPCMethod{"getpgnauditactivity","Read a bounded global audit activity projection from the authenticated current branch. No expected answers, private keys, or inferred GPU progress.",{
  {"after_height",RPCArg::Type::NUM,RPCArg::Default{0},"Last observed accepted height; zero establishes a current snapshot"},
  {"limit",RPCArg::Type::NUM,RPCArg::Default{64},"Maximum report identities in this response,1 through100"},
  {"watched_requests",RPCArg::Type::ARR,RPCArg::Optional::OMITTED,"Previously displayed reports whose terminal states must be retained",{{"request_id",RPCArg::Type::STR_HEX,RPCArg::Optional::NO,"Canonical public report request"}}}},
 RPCResult{RPCResult::Type::OBJ_DYN,"","PGN_AUDIT_ACTIVITY_V1 global counts, bounded rows and explicit sampling limits",{{RPCResult::Type::ELISION,"","One authenticated chain anchor and public audit states"}}},RPCExamples{""},
 [](const RPCMethod&,const JSONRPCRequest& request)->UniValue{
  const auto after=request.params[0].isNull()?0:request.params[0].getInt<int64_t>(),limit=request.params[1].isNull()?64:request.params[1].getInt<int64_t>();
  if(after<0||limit<1||limit>100)throw JSONRPCError(RPC_INVALID_PARAMETER,"Bounded activity height and report limit required");
  std::vector<uint256> watched;std::set<uint256> distinct;
  if(!request.params[2].isNull())for(const auto& item:request.params[2].get_array().getValues()){
   if(!item.isStr())throw JSONRPCError(RPC_INVALID_PARAMETER,"Canonical watched report required");const auto text=item.get_str();const auto id=uint256::FromHex(text);
   if(!id||id->IsNull()||id->GetHex()!=text||!distinct.insert(*id).second||watched.size()>=size_t(limit))throw JSONRPCError(RPC_INVALID_PARAMETER,"Distinct watched reports must fit the response limit");watched.push_back(*id);
  }
  auto& manager=EnsureAnyChainman(request.context);LOCK(cs_main);RequireNative(manager);auto& tip=Tip(manager);const auto history=ReadOwnHistory(manager);const auto ledger=ReadRpcAuditLedger(manager,history,tip);
  if(!ledger)throw JSONRPCError(RPC_MISC_ERROR,"Authenticated audit history held");
  const bool rebase=after==0||after>tip.nHeight;uint64_t passed_since=0;
  const auto selected=SelectAuditActivity(*ledger,watched,size_t(limit),[&](const NativeReportAudit& report){
   AuditActivityRating rating;
   for(const auto& item:report.jobs)if(item){const auto& job=*item;const bool active=job.stage==NativeAuditJob::Committed||(job.stage==NativeAuditJob::Assigned&&!NativeAuditAssignmentExpired(job,tip.nHeight,tip.GetMedianTimePast()));rating.active_jobs+=active;
    const auto changed=std::max(job.issued,job.passed_height);rating.newest_height=std::max(rating.newest_height,int64_t(changed));rating.recent|=!rebase&&changed>after;
    if(!rebase&&job.stage==NativeAuditJob::Passed&&job.passed_height>after)++passed_since;
   }return rating;
  });
  UniValue rows{UniValue::VARR};
  if(!selected.requests.empty()){
   UniValue ids{UniValue::VARR};for(const auto& id:selected.requests)ids.push_back(id.GetHex());UniValue params{UniValue::VARR};params.push_back(0);params.push_back(selected.requests.size());params.push_back(UniValue{});params.push_back(ids);
   auto nested=request;nested.strMethod="getpgnauditstate";nested.params=std::move(params);const auto states=getpgnauditstate().HandleRequest(nested);
   for(auto row:states.getValues()){const auto id=uint256::FromHex(row["request_id"].get_str());CHECK_NONFATAL(id);const auto& report=ledger->at(*id);row.pushKV("start",report.range.start.convert_to<std::string>());row.pushKV("end",(report.range.start+report.range.length).convert_to<std::string>());rows.push_back(row);}
  }
  UniValue state{UniValue::VOBJ};state.pushKV("genesis",manager.GetConsensus().hashGenesisBlock.GetHex());state.pushKV("bestblockhash",tip.GetBlockHash().GetHex());state.pushKV("height",tip.nHeight);state.pushKV("median_time_past",tip.GetMedianTimePast());
  UniValue totals{UniValue::VOBJ};totals.pushKV("active_reports",selected.active_reports);totals.pushKV("active_jobs",selected.active_jobs);totals.pushKV("recent_reports",selected.recent_reports);totals.pushKV("passed_audits_since_height",passed_since);totals.pushKV("selected_active_reports",selected.selected_active_reports);totals.pushKV("selected_recent_reports",selected.selected_recent_reports);
  UniValue absent{UniValue::VARR};for(const auto& id:selected.absent)absent.push_back(id.GetHex());
  UniValue out{UniValue::VOBJ};out.pushKV("schema","PGN_AUDIT_ACTIVITY_V1");out.pushKV("state",state);out.pushKV("scope","global_counts_with_bounded_public_job_rows");out.pushKV("after_height",after);out.pushKV("rebase",rebase);out.pushKV("totals",totals);out.pushKV("truncated",selected.active_reports>selected.selected_active_reports||selected.recent_reports>selected.selected_recent_reports);out.pushKV("absent_watched_requests",absent);out.pushKV("audits",rows);
  if(out.write().size()>524288)throw JSONRPCError(RPC_MISC_ERROR,"Audit activity response exceeds its byte budget; choose a smaller limit");return out;
 }};
}

RPCMethod getpgnworkview(){
 return RPCMethod{"getpgnworkview","Read a bounded coherent public work projection under one native chain lock. No expected audit answers, report salts or wallet data.",{
  {"kind",RPCArg::Type::STR,RPCArg::Optional::NO,"tickets, audits or ticket_series (block offset from tip)"},
  {"offset",RPCArg::Type::NUM,RPCArg::Default{0},"First row in current branch order"},
  {"limit",RPCArg::Type::NUM,RPCArg::Default{100},"Page size, 1 through 100 (2048 for ticket_series)"},
  {"request_id",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Exact request lookup"},
  {"corpus",RPCArg::Type::BOOL,RPCArg::Default{false},"Include the exact A2 deposit location and award threshold in audited ticket pages"}},
 RPCResult{RPCResult::Type::OBJ_DYN,"","Bounded PGN_WORK_VIEW_V1 snapshot",{{RPCResult::Type::ELISION,"","Authenticated state, reports and matching public audit jobs at one tip"}}},RPCExamples{""},
 [](const RPCMethod&,const JSONRPCRequest& request)->UniValue{
  const auto kind=request.params[0].get_str();const bool series=kind=="ticket_series";
  if(!series&&kind!="tickets"&&kind!="audits")throw JSONRPCError(RPC_INVALID_PARAMETER,"Unknown work projection");
  const auto offset=request.params[1].isNull()?0:request.params[1].getInt<int64_t>(),limit=request.params[2].isNull()?100:request.params[2].getInt<int64_t>();
  if(offset<0||limit<1||limit>(series?2048:100)||(series&&!request.params[3].isNull()))
   throw JSONRPCError(RPC_INVALID_PARAMETER,"Bounded work page required");
  const bool exact=!request.params[3].isNull();if(exact){const auto text=request.params[3].get_str();const auto id=uint256::FromHex(text);if(!id||id->IsNull()||id->GetHex()!=text||offset!=0||limit!=1)throw JSONRPCError(RPC_INVALID_PARAMETER,"Exact lookup requires a canonical nonzero request, offset0 and limit1");}
  auto& manager=EnsureAnyChainman(request.context);LOCK(cs_main);RequireNative(manager);
  // Existing authenticated projections are reused inside this single recursive
  // chain lock. They cannot observe different accepted tips between components.
  const auto invoke=[&](const char* method,const RPCMethod& handler,UniValue params){auto nested=request;nested.strMethod=method;nested.params=std::move(params);return handler.HandleRequest(nested);};
  const bool goldOnly=manager.m_options.pgn_candidate_bootstrap_budget->gold_only ||
       NativeArchiveFreeGold(manager.GetConsensus().hashGenesisBlock);
  const bool corpus=!request.params[4].isNull()&&request.params[4].get_bool();
  if(corpus&&(!goldOnly||kind!="tickets"||exact))
   throw JSONRPCError(RPC_INVALID_PARAMETER,"Corpus requires a paginated audited ticket projection");
  // Tab 02 only. Count the same ledger rows at the same settlement heights
  // as the tickets projection. A zero is a read block with no settlements.
  const auto settledHeight=[](const NativeReportAudit& row){return std::max(row.jobs[0]->passed_height,row.jobs[1]->passed_height);};
  if(series){
   const auto& tip=Tip(manager);
   if(!goldOnly||offset>tip.nHeight)throw JSONRPCError(RPC_INVALID_PARAMETER,"Gold ticket series outside current chain");
   const auto history=ReadOwnHistory(manager);
   const auto ledger=ReadRpcAuditLedger(manager,history,tip);
   if(!ledger)throw JSONRPCError(RPC_MISC_ERROR,"Authenticated audit history held");
   const int high=tip.nHeight-static_cast<int>(offset);
   const int low=std::max(0,high-static_cast<int>(limit)); // exclusive, never count genesis
   std::vector<int64_t> counts(high-low);
   for(const auto& entry:*ledger){
    const auto& row=entry.second;
    if(!row.jobs[0]||!row.jobs[1])continue;
    const int64_t height=settledHeight(row);
    if(height>low&&height<=high&&NativeAuditReportQualified(*ledger,row))++counts[high-height];
   }
   UniValue blocks{UniValue::VARR};
   auto* block=tip.GetAncestor(high);
   for(auto count:counts){
    if(!block||!block->phashBlock)throw JSONRPCError(RPC_MISC_ERROR,"Missing series block");
    UniValue point{UniValue::VARR};point.push_back(block->GetBlockTime());point.push_back(count);
    blocks.push_back(std::move(point));block=block->pprev;
   }
   if(!block||!block->phashBlock)throw JSONRPCError(RPC_MISC_ERROR,"Missing series anchor");
   UniValue state{UniValue::VOBJ};state.pushKV("genesis",manager.GetConsensus().hashGenesisBlock.GetHex());
   state.pushKV("height",tip.nHeight);state.pushKV("bestblockhash",tip.GetBlockHash().GetHex());
   UniValue out{UniValue::VOBJ};out.pushKV("schema","PGN_WORK_VIEW_V1");out.pushKV("kind",kind);
   out.pushKV("offset",offset);out.pushKV("limit",limit);out.pushKV("state",std::move(state));
   out.pushKV("previous",block->GetBlockHash().GetHex());out.pushKV("blocks",std::move(blocks));
   // A single-block hover may also show the public winner. Settlement
   // recipients need not include the winner. Use the same evidence as the
   // leaderboard, including a follow-up Gold of an earlier request.
   if(limit==1&&high>0){
    const auto& budget=*manager.m_options.pgn_candidate_science_budget;
    try{
     const auto loaded=history.archive.Load(manager.ActiveChainstate().CoinsTip(),tip,high,budget.schedule.archive);
     if(loaded.block&&loaded.block->Coinbase()&&loaded.block->Block()==tip.GetAncestor(high)->GetBlockHash()){
      const auto& coinbase=*loaded.block->Coinbase();
      if(const auto due=PaidWithoutClaim(manager,*tip.GetAncestor(high));due&&due->gold){
       out.pushKV("winner_script",HexStr(due->gold->owner));
       return out;
      }
      const auto winner=ReadLeaderboardWinner(coinbase,{0,budget.maximum_payload_bytes,32,0});
      const auto claim=compact_gold_audit::ReadGoldClaim(coinbase,{budget.maximum_payload_bytes,1,budget.signature});
      const auto it=ledger->find(winner.request);
      const auto* report=it==ledger->end()?nullptr:&it->second;
      std::string miner;
      if(claim&&claim->request==winner.request)miner=HexStr(claim->owner);
      else if(!claim&&!compact_gold_audit::HasGoldClaim(coinbase)&&report&&report->report.height<high&&
              report->details_root==winner.report_root&&NativeAuditReportQualified(*ledger,*report)&&
              NativeGoldFollowupsActive(manager.GetConsensus().hashGenesisBlock,*block,budget))
       miner=HexStr(report->owner);
      if(!miner.empty()){
       out.pushKV("winner_script",miner);
       if(report&&HexStr(report->owner)==miner&&report->details_root==winner.report_root){
        const auto label=DisclosedPublicAttribution(report->owner_reveal,report->report.commitment.root.GetHex(),
            [](std::string_view raw){return HexStr(AuditSha(Bytes{raw.begin(),raw.end()}));});
        if(label)out.pushKV("winner_name",(*label)["name"].get_str());
       }
      }
     }
    }catch(const std::invalid_argument&){ /* Optional attribution unavailable. */ }
     catch(const std::runtime_error&){ /* Keep independently verified counts. */ }
   }
   return out;
  }
  UniValue parameters{UniValue::VARR};parameters.push_back(kind=="tickets"&&!goldOnly?offset:0);parameters.push_back(kind=="tickets"&&!goldOnly?limit:1);parameters.push_back(goldOnly?UniValue{}:request.params[3]);
  UniValue state{UniValue::VOBJ},reports{UniValue::VARR},audits{UniValue::VARR};
  if(corpus){
   const auto& tip=Tip(manager);
   state.pushKV("genesis",manager.GetConsensus().hashGenesisBlock.GetHex());
   state.pushKV("bestblockhash",tip.GetBlockHash().GetHex());
   state.pushKV("height",tip.nHeight);
  }else{
   state=invoke("getpgnstate",getpgnstate(),parameters);
  }
  if(goldOnly){
   const auto& tip=Tip(manager);const auto history=ReadOwnHistory(manager);
   const auto ledger=ReadRpcAuditLedger(manager,history,tip);
   if(!ledger)throw JSONRPCError(RPC_MISC_ERROR,"Authenticated audit history held");
   const auto& budget=*manager.m_options.pgn_candidate_science_budget;
   const auto policy=ReadChainRangePolicy(manager.ActiveChainstate().CoinsTip(),tip,history.archive,budget.schedule.archive,budget.policy);
   if(!policy.policy)throw JSONRPCError(RPC_MISC_ERROR,"Authenticated range policy held");
   const auto& domain=policy.policy->Definition();
   std::vector<const NativeReportAudit*> rows;
   std::map<const NativeReportAudit*,uint256> tickets;  // a ticket without a Gold, audited: its ledger key
   for(const auto& [id,row]:*ledger){
    // A ticket without a Gold sits under its audit key; asked by its own request it must still be found.
    if((!exact||id.GetHex()==request.params[3].get_str()||row.report.commitment.request.GetHex()==request.params[3].get_str())
       &&row.jobs[0]&&row.jobs[1]&&NativeAuditReportQualified(*ledger,row)){
     rows.push_back(&row);
     if(id!=row.report.commitment.request)tickets.emplace(&row,id);
    }
   }
   std::sort(rows.begin(),rows.end(),[&](const auto* left,const auto* right){
    const auto l=settledHeight(*left),r=settledHeight(*right);
    return l!=r?l>r:left->range.start<right->range.start;
   });
   UniValue leases{UniValue::VARR},ids{UniValue::VARR};
   const auto first=std::min<uint64_t>(offset,rows.size());
   const auto end=first+std::min<uint64_t>(limit,rows.size()-first);
   for(auto index=first;index<end;++index){
    const auto& row=*rows[index];const auto& commitment=row.report.commitment;
    const auto height=settledHeight(row);const auto* block=tip.GetAncestor(height);
    if(!block||!block->phashBlock||height<=0)throw JSONRPCError(RPC_MISC_ERROR,"Authenticated Gold settlement held");
    const Integer number=(row.range.start-TicketGridOrigin(domain))/domain.width+1;
    const Integer upper=row.range.start+row.range.length;
    UniValue lease{UniValue::VOBJ};lease.pushKV("request",commitment.request.GetHex());
    lease.pushKV("gold",!tickets.contains(&row));
    lease.pushKV("ticket_number",number.convert_to<std::string>());
    lease.pushKV("start",row.range.start.convert_to<std::string>());lease.pushKV("end",upper.convert_to<std::string>());
    lease.pushKV("state","audits_passed");lease.pushKV("settlement_height",height);
    lease.pushKV("report_root",commitment.root.GetHex());lease.pushKV("miner_script",HexStr(row.owner));
    leases.push_back(std::move(lease));
    // A ticket row is read under its ledger key (getpgnauditstate), with its own request beside it.
    const auto ticket_key=tickets.find(&row);
    const auto row_id=ticket_key==tickets.end()?commitment.request:ticket_key->second;
    UniValue report{UniValue::VOBJ};report.pushKV("request_id",row_id.GetHex());
    report.pushKV("gold",ticket_key==tickets.end());
    if(ticket_key!=tickets.end())report.pushKV("ticket_request",commitment.request.GetHex());
    report.pushKV("ticket",HexStr(commitment.ticket));report.pushKV("report_root",commitment.root.GetHex());
    report.pushKV("block",block->GetBlockHash().GetHex());report.pushKV("height",height);
    if (row.compact_gold_proof) {
        const auto* commitment_block=tip.GetAncestor(row.report.height);
        const auto private_genesis=NativeArchiveFreeGold(manager.GetConsensus().hashGenesisBlock);
        if (!commitment_block || !commitment_block->phashBlock || row.report.height<=0 ||
            row.report.height>height || (row.report.height==height&&!private_genesis) ||
            commitment_block->GetBlockHash()!=row.report.block)
            throw JSONRPCError(RPC_MISC_ERROR,"Authenticated Gold report commitment held");
        report.pushKV("commitment_block",row.report.block.GetHex());
        report.pushKV("commitment_height",row.report.height);
        if (private_genesis && row.report.height==height) {
            report.pushKV("challenge_anchor",row.report.commitment.parent.GetHex());
        }
    }
    report.pushKV("miner_script",HexStr(row.owner));report.pushKV("state","audits_passed");
    if(corpus){
     // On archive-free chains row.report.block is the receipt carrier. The
     // accepted placement fact identifies the earlier block holding the A2 deposit.
     using namespace compact_gold_audit;
     const auto& chain=manager.GetConsensus().hashGenesisBlock;
     const auto& view=manager.ActiveChainstate().CoinsTip();
     const auto range=GoldPhysicalRange(domain,row.range.start);
     const bool member=ticket_key!=tickets.end();
     GoldClaim claim{};
     claim.request=commitment.request;
     claim.owner=row.owner;
     std::optional<FactClaim> fact;
     if(member)fact=view.GetPgnFact(AutonomousTicketDepositKey(chain,claim));
     else if(range)fact=view.GetPgnFact(GoldPhysicalClaimKey(chain,*range));
     const auto* placed=fact ? BranchIndex(tip,manager.m_blockman.LookupBlockIndex(fact->block)) : nullptr;
     const auto chain_rules=GoldChainRulesFor(chain);
     if(placed&&placed->nHeight>0&&placed->nHeight<=height&&
        AutonomousAuditsActive(chain_rules,placed->nHeight)){
      report.pushKV("deposit_block",placed->GetBlockHash().GetHex());
      report.pushKV("deposit_height",placed->nHeight);
     }else{
      report.pushKV("deposit_block",UniValue{});
      report.pushKV("deposit_height",UniValue{});
     }
     // Same historical target block as ReadLeaderboardGoldRecords.
     const bool early=std::ranges::all_of(row.jobs,[&](const auto& job){
      return job&&job->passed_height==row.report.height&&job->issued==row.jobs.front()->issued;
     });
     const auto target_height=row.ticket_start ? *row.ticket_start+1 :
         early ? row.jobs.front()->issued : row.report.height;
     const auto* judged=tip.GetAncestor(target_height);
     if(judged&&judged->pprev&&judged->nNonce==0){
      const auto median=judged->pprev->GetMedianTimePast();
      const auto hourly=ConfiguredNativeHourlyMerit(chain);
      if((hourly&&hourly->median_time<=median)||
         (HourlyTenthsActive(chain_rules,median)&&!SteadyTargetActive(chain_rules,median))){
       const auto quote=pgn::discussion::DecodeHourlyTarget(judged->nBits,std::numeric_limits<uint32_t>::max());
       if(quote){
        report.pushKV("rosette_target_numerator",quote->proof_numerator);
        report.pushKV("rosette_target_denominator",quote->proof_denominator);
       }
      }else{
       report.pushKV("rosette_target_numerator",judged->nBits);
       report.pushKV("rosette_target_denominator",65536);
      }
     }
    }
    report.pushKV("scientific_accepted",true);reports.push_back(std::move(report));
    ids.push_back(row_id.GetHex());
   }
   state.pushKV("lease_offset",offset);state.pushKV("active_lease_count",uint64_t(rows.size()));
   state.pushKV("leases",std::move(leases));
   if(!ids.empty()){
    parameters=UniValue{UniValue::VARR};parameters.push_back(0);parameters.push_back(limit);parameters.push_back(UniValue{});
    parameters.push_back(std::move(ids));parameters.push_back(tip.GetBlockHash().GetHex());
    audits=invoke("getpgnauditstate",getpgnauditstate(),std::move(parameters));
   }
  }else if(kind=="audits"||exact){
   parameters=UniValue{UniValue::VARR};parameters.push_back(offset);parameters.push_back(limit);parameters.push_back(request.params[3]);reports=invoke("getpgnreports",getpgnreports(),parameters);
   if(!reports.empty()){
    parameters=UniValue{UniValue::VARR};parameters.push_back(0);parameters.push_back(limit);parameters.push_back(UniValue{});
    UniValue ids{UniValue::VARR};for(const auto& report:reports.getValues())ids.push_back(report["request_id"]);parameters.push_back(ids);
    audits=invoke("getpgnauditstate",getpgnauditstate(),parameters);
   }
  }
  UniValue out{UniValue::VOBJ};out.pushKV("schema","PGN_WORK_VIEW_V1");out.pushKV("kind",kind);out.pushKV("offset",offset);out.pushKV("limit",limit);if(exact)out.pushKV("request_id",request.params[3]);if(corpus)out.pushKV("corpus",true);out.pushKV("state",state);out.pushKV("reports",reports);out.pushKV("audits",audits);
  if(out.write().size()>524288)throw JSONRPCError(RPC_MISC_ERROR,"Work projection exceeds response budget; choose a smaller page");return out;
 }};
}

RPCMethod getpgnticketatlas(){
 return RPCMethod{"getpgnticketatlas","Read exact bounded ticket-atlas bins and up to100 details at one verified current tip. Empty space is not completed coverage.",{
  {"start",RPCArg::Type::STR,RPCArg::Optional::OMITTED,"Inclusive integer viewport bound; omit both bounds for the full policy domain"},
  {"end",RPCArg::Type::STR,RPCArg::Optional::OMITTED,"Exclusive integer viewport bound"},
  {"bins",RPCArg::Type::NUM,RPCArg::Default{256},"Maximum display bins,1 through512"}},
  RPCResult{RPCResult::Type::OBJ_DYN,"","PGN_TICKET_ATLAS_V1",{{RPCResult::Type::ELISION,"","One chain anchor,exact domain,non-overlapping bins,counts and bounded public details"}}},RPCExamples{""},
  [](const RPCMethod&,const JSONRPCRequest& request)->UniValue{
   auto& manager=EnsureAnyChainman(request.context);LOCK(cs_main);RequireNative(manager);auto& active=manager.ActiveChainstate();auto& tip=Tip(manager);
   const auto history=ReadOwnHistory(manager);const auto& budget=*manager.m_options.pgn_candidate_science_budget;
   const auto policy=ReadChainRangePolicy(active.CoinsTip(),tip,history.archive,budget.schedule.archive,budget.policy);
   if(!policy.policy)throw JSONRPCError(RPC_MISC_ERROR,"Authenticated range policy held");
   const auto& definition=policy.policy->Definition();const Integer origin=TicketGridOrigin(definition);
   const Integer limit=definition.limit.value_or(definition.origin+definition.width*definition.slots);
   const auto integer=[](const UniValue& value)->Integer{
    const auto text=value.get_str();if(text.empty()||text.size()>160||(text.size()>1&&text.front()=='0')||
     !std::all_of(text.begin(),text.end(),[](char c){return c>='0'&&c<='9';}))
      throw JSONRPCError(RPC_INVALID_PARAMETER,"Canonical unsigned decimal viewport required");
    return Integer(text);
   };
   if(request.params[0].isNull()!=request.params[1].isNull())throw JSONRPCError(RPC_INVALID_PARAMETER,"Supply both atlas bounds or neither");
   const Integer start=request.params[0].isNull()?origin:integer(request.params[0]),end=request.params[1].isNull()?limit:integer(request.params[1]);
   const auto bins=request.params[2].isNull()?256:request.params[2].getInt<int64_t>();
   if(start<origin||end>limit||start>=end||bins<1||bins>512)throw JSONRPCError(RPC_INVALID_PARAMETER,"Atlas viewport outside policy or display budget");
   const auto ledger=ReadRpcAuditLedger(manager,history,tip);if(!ledger)throw JSONRPCError(RPC_MISC_ERROR,"Authenticated audit state held");
   TicketAtlasProjection projection(start,end,size_t(bins));UniValue details{UniValue::VARR};uint64_t visible{};
   std::optional<Integer> observed_start,observed_end;
   const auto add=[&](const uint256& request_id,const Integer& first,const Integer& last,
                      const CScript& miner,AtlasStage stage,const NativeReportAudit* report,
                      const uint256* audit_key=nullptr){
    if(!observed_start)observed_start=first;
    observed_end=last;
    // A range settled twice is covered once (TicketAtlasProjection::AddCovered, Astra borne 10).
    if(!projection.AddCovered(first,last,stage))return;
    ++visible;if(details.size()>=100)return;
    UniValue row{UniValue::VOBJ};row.pushKV("request",request_id.GetHex());
    // Link a settled member to the same owner-specific key as the ticket table.
    if(audit_key&&*audit_key!=request_id)row.pushKV("audit_request",audit_key->GetHex());
    row.pushKV("start",first.convert_to<std::string>());row.pushKV("end",last.convert_to<std::string>());
    const Integer number=(first-origin)/definition.width+1;row.pushKV("ticket_number",number.convert_to<std::string>());
    row.pushKV("stage",AtlasStageNames[size_t(stage)]);row.pushKV("miner_script",HexStr(miner));
    if(report)if(const auto label=DisclosedPublicAttribution(report->owner_reveal,report->report.commitment.root.GetHex(),[](std::string_view raw){return HexStr(AuditSha(Bytes{raw.begin(),raw.end()}));}))row.pushKV("public_attribution",*label);
    details.push_back(row);
   };
   if(manager.m_options.pgn_candidate_bootstrap_budget->gold_only){
    // Assignments and in-flight audits travel outside the Gold chain. The
    // verified ledger is the canonical source for its settled atlas ranges.
    std::vector<const NativeAuditLedger::value_type*> settled;
    for(const auto& entry:*ledger){
     if(NativeAuditReportQualified(*ledger,entry.second))settled.push_back(&entry);
    }
    // Same range, one marker. Prefer the newest settlement as in getpgnworkview.
    const auto height=[](const NativeReportAudit& r){return std::max(r.jobs[0]->passed_height,r.jobs[1]->passed_height);};
    std::sort(settled.begin(),settled.end(),[&](const auto* left,const auto* right){
     const auto& a=left->second;const auto& b=right->second;
     if(a.range.start!=b.range.start)return a.range.start<b.range.start;
     const auto h=height(a),k=height(b);
     return h!=k?h>k:left->first<right->first;
    });
    for(const auto* entry:settled){
     const auto& [key,report]=*entry;
     add(report.report.commitment.request,report.range.start,report.range.start+report.range.length,
         report.owner,AtlasStage::Passed,&report,&key);
    }
   }else{
    const auto complete=VisitCandidateRangeSchedule(active.CoinsTip(),tip,*policy.policy,history.archive,budget.schedule,[&](const CandidateRangeLease& lease){
     AtlasStage stage=AtlasStage::Assigned;const auto found=ledger->find(lease.owner.Id());
     if(lease.report_root){
      if(found==ledger->end()||found->second.report.commitment.root!=*lease.report_root)throw JSONRPCError(RPC_MISC_ERROR,"Atlas report anchor mismatch");
      const auto& report=found->second;stage=AtlasStage::Pending;
      if(NativeAuditReportQualified(*ledger,report))stage=AtlasStage::Passed;
      else for(const auto& slot:report.jobs)if(slot){
       if(slot->stage==NativeAuditJob::Failed){stage=AtlasStage::Failed;break;}
       if(slot->stage!=NativeAuditJob::Assigned||!NativeAuditAssignmentExpired(*slot,tip.nHeight,tip.GetMedianTimePast()))stage=AtlasStage::Checking;
      }
     }
     add(lease.owner.Id(),lease.assignment.start,lease.assignment.end,lease.owner.Request().miner,stage,
         found==ledger->end()?nullptr:&found->second);
    });
    if(!complete.schedule)throw JSONRPCError(RPC_MISC_ERROR,"Complete authenticated atlas history held");
   }
   const auto amounts=[](const std::array<AtlasAmount,5>& stages){UniValue out{UniValue::VOBJ};for(size_t s=0;s<stages.size();++s){UniValue value{UniValue::VOBJ};value.pushKV("tickets",stages[s].tickets);value.pushKV("positions",stages[s].positions.convert_to<std::string>());out.pushKV(AtlasStageNames[s],value);}return out;};
   UniValue out{UniValue::VOBJ};out.pushKV("schema","PGN_TICKET_ATLAS_V1");out.pushKV("genesis",manager.GetConsensus().hashGenesisBlock.GetHex());out.pushKV("bestblockhash",tip.GetBlockHash().GetHex());out.pushKV("height",tip.nHeight);
   out.pushKV("range_origin",origin.convert_to<std::string>());out.pushKV("range_limit",limit.convert_to<std::string>());out.pushKV("ticket_width",definition.width.convert_to<std::string>());
   out.pushKV("start",start.convert_to<std::string>());out.pushKV("end",end.convert_to<std::string>());out.pushKV("tracked_assignments",projection.AllAssignments());out.pushKV("overlapping_assignments",projection.OverlappingAssignments());out.pushKV("visible_assignments",visible);
   out.pushKV("current_assignments_complete",true);out.pushKV("details_truncated",visible>details.size());out.pushKV("details",details);out.pushKV("totals",amounts(projection.Totals()));
   if(observed_start){out.pushKV("observed_start",observed_start->convert_to<std::string>());out.pushKV("observed_end",observed_end->convert_to<std::string>());}
   UniValue values{UniValue::VARR};for(const auto& bin:projection.Bins()){UniValue value{UniValue::VOBJ};value.pushKV("start",bin.start.convert_to<std::string>());value.pushKV("end",bin.end.convert_to<std::string>());value.pushKV("stages",amounts(bin.stages));values.push_back(value);}out.pushKV("bins",values);
   if(out.write().size()>524288){
    // Optional links must never displace a valid V1 detail or force a smaller viewport.
    UniValue legacy{UniValue::VARR};
    for(const auto& row:details.getValues()){
     UniValue item{UniValue::VOBJ};
     for(const auto& name:row.getKeys())if(name!="audit_request")item.pushKV(name,row[name]);
     legacy.push_back(std::move(item));
    }
    out.pushKV("details",std::move(legacy));
    if(out.write().size()>524288)throw JSONRPCError(RPC_MISC_ERROR,"Atlas byte budget exceeded; request fewer bins");
   }
   return out;
  }};
}
#include "native_detached_audit_preview.inc"
#include "native_ticket_lane_preview.inc"

// Mirror only the time cutoff in PrepareNativeAuditSettlement. Running the full
// settlement here would rebuild the ledger and group every recipient per RPC page.
struct RpcAuditWindow { uint64_t golds; int32_t height; };

std::optional<RpcAuditWindow> RpcClosedAuditWindow(const CCoinsView& view, const CBlockIndex& parent,
                                                   const AuditSettlementBalances& done, uint32_t pay_seconds)
{
    const auto period = [&](const CBlockIndex& index) {
        return (index.GetMedianTimePast() - 345600) / int64_t(pay_seconds); // Monday 00:00 UTC
    };
    const auto now = period(parent);
    int32_t low = done.completed_height, high = parent.nHeight;
    while (low < high) {
        const int32_t middle = low + (high - low + 1) / 2;
        const auto* ancestor = parent.GetAncestor(middle);
        if (!ancestor) return {};
        if (period(*ancestor) < now) low = middle;
        else high = middle - 1;
    }
    // End the credit window at the last Gold, even if later blocks closed the week.
    for (const auto* index = parent.GetAncestor(low); index && index->nHeight > done.completed_height; index = index->pprev) {
        const auto step = view.GetPgnIssuanceForward(index->GetBlockHash());
        if (!step || !step->Valid() || !step->before || !step->after.epochs ||
            step->after.tip != index->GetBlockHash()) return {};
        const auto golds = step->after.epochs->golds;
        if (golds == (step->before->epochs ? step->before->epochs->golds : 0)) continue;
        if (golds < done.completed_golds) return {};
        return RpcAuditWindow{golds, index->nHeight};
    }
    return RpcAuditWindow{done.completed_golds, done.completed_height};
}

RPCMethod getpgnauditpaymentstate()
{
    return RPCMethod{"getpgnauditpaymentstate",
        "Read a bounded batch of verified credits and the certified payment cursor at the active Gold parent.", {
        {"head_hash", RPCArg::Type::STR_HEX, RPCArg::Optional::NO, "Exact active Gold parent"},
        {"offset", RPCArg::Type::NUM, RPCArg::Default{0}, "Starting verified credit"},
        {"limit", RPCArg::Type::NUM, RPCArg::Default{100}, "Maximum credits, up to 1000"}},
        RPCResult{RPCResult::Type::OBJ_DYN, "", "Native audit payment snapshot", {
            {RPCResult::Type::ELISION, "", "Branch, verified payout window, cursor and credits"}}}, RPCExamples{""},
        [](const RPCMethod&, const JSONRPCRequest& request) -> UniValue {
            auto& manager = EnsureAnyChainman(request.context);
            LOCK(cs_main);
            RequireNative(manager);
            const auto& tip = Tip(manager);
            const auto head = tip.GetBlockHash().GetHex();
            const auto genesis = manager.GetConsensus().hashGenesisBlock;
            if (request.params[0].get_str() != head)
                throw JSONRPCError(RPC_INVALID_PARAMETER, "Audit payment parent is no longer active");
            const auto offset = request.params[1].isNull() ? 0 : request.params[1].getInt<int64_t>();
            const auto limit = request.params[2].isNull() ? 100 : request.params[2].getInt<int64_t>();
            if (offset < 0 || limit < 1 || limit > 1000)
                throw JSONRPCError(RPC_INVALID_PARAMETER, "Expected bounded verified audit credits");

            const auto& budget = *manager.m_options.pgn_candidate_science_budget;
            auto& coins = manager.ActiveChainstate().CoinsTip();
            const auto history = ReadOwnHistory(manager);
            const auto policy = ReadChainMonetaryPolicy(coins, tip, history.archive, budget.schedule.archive, budget.policy);
            const auto money = coins.GetPgnIssuanceState();
            if (!policy.policy || !policy.policy->Epochs() || !policy.policy->Audits() ||
                !money || !money->epochs || !money->pools || !money->audit_settlement ||
                !money->audit_settlement->grouped || !UsesGoldTestnet(genesis))
                throw JSONRPCError(RPC_MISC_ERROR, "Certified audit payment state unavailable");
            const auto& definition = *policy.policy->Epochs();
            if (!definition.audit_period || money->epochs->last_gold_height != tip.nHeight)
                throw JSONRPCError(RPC_MISC_ERROR, "No active Gold parent for certified audit payments");
            const auto& state = *money->audit_settlement;
            const auto& cursor = state.active;
            const auto pay_seconds = GoldChainRulesFor(policy.policy->Chain()).audit_pay_seconds;
            uint64_t cutoff;
            int32_t through;
            if (cursor) {
                cutoff = cursor->golds;
                through = cursor->height;
            } else if (pay_seconds) {
                const auto closed = RpcClosedAuditWindow(coins, tip, state, pay_seconds);
                if (!closed)
                    throw JSONRPCError(RPC_MISC_ERROR, "Weekly audit payment history unavailable");
                cutoff = closed->golds;
                through = closed->height;
            } else {
                cutoff = money->epochs->golds / definition.audit_period * definition.audit_period;
                through = tip.nHeight;
            }
            const auto reserved = QuoteCumulativeAuditAccrual(definition, cutoff);
            if (!reserved)
                throw JSONRPCError(RPC_MISC_ERROR, "Certified audit accrual unavailable");
            // A closed week with no recipients carries its reserve to the next cutoff.
            CAmount pot{};
            if (cursor) pot = cursor->pot;
            else if (!pay_seconds || cutoff > state.completed_golds)
                pot = std::max<CAmount>(0, *reserved - state.total_paid);
            if ((!cursor && pot > money->pools->audit) ||
                (cursor && (!tip.GetAncestor(through) || tip.GetAncestor(through)->GetBlockHash() != cursor->cutoff)))
                throw JSONRPCError(RPC_MISC_ERROR, "Certified audit cursor is inconsistent with this branch");
            UniValue out{UniValue::VOBJ};
            out.pushKV("schema", "PGN_NATIVE_AUDIT_PAYMENT_STATE_V1");
            out.pushKV("genesis", genesis.GetHex());
            out.pushKV("parent", head);
            out.pushKV("height", tip.nHeight);
            out.pushKV("completed_height", state.completed_height);
            out.pushKV("cutoff_golds", cutoff);
            out.pushKV("cutoff_height", through);
            out.pushKV("page_outputs", uint64_t(policy.policy->Audits()->page_outputs));
            out.pushKV("pot_atomic", std::to_string(pot));
            out.pushKV("next_output", cursor ? cursor->next : uint64_t{0});
            out.pushKV("active_root", cursor ? cursor->root.GetHex() : std::string{});

            UniValue credits{UniValue::VARR};
            int64_t total = 0;
            if (pot > 0) {
                const auto ledger = ReadRpcAuditLedger(manager, history, tip);
                if (!ledger)
                    throw JSONRPCError(RPC_MISC_ERROR, "Authenticated audit history unavailable");
                VisitAuditSettlementTasks(*ledger, state.completed_height, through,
                    [&](const uint256& request_id, const uint256&, uint8_t slot, const NativeAuditJob& job) {
                        if (total++ < offset || credits.size() >= size_t(limit)) return;
                        UniValue entry{UniValue::VARR};
                        entry.push_back(request_id.GetHex());
                        entry.push_back(uint64_t(slot));
                        entry.push_back(HexStr(job.actor));
                        credits.push_back(std::move(entry));
                    });
            }
            out.pushKV("total_credits", total);
            out.pushKV("credits", std::move(credits));
            return out;
        }};
}

RPCMethod getpgnnetworkmetrics(){
 return RPCMethod{"getpgnnetworkmetrics","Read bounded chain-derived merit, reported search throughput and durable audit queue statistics. Reported throughput is not proof of audited work or online hardware.",{
  {"maximum_points",RPCArg::Type::NUM,RPCArg::Default{96},"Sample budget, 2 through 256"},
  {"span_seconds",RPCArg::Type::NUM,RPCArg::Default{86400},"Visible history, 60 through 604800 seconds"},
  {"window_seconds",RPCArg::Type::NUM,RPCArg::Default{600},"Throughput window, 30 through 86400 chain seconds"}},
 RPCResult{RPCResult::Type::OBJ_DYN,"","Bounded PGN_NETWORK_METRICS_V1 snapshot",{{RPCResult::Type::ELISION,"","Public metrics; no report answers or wallet data"}}},RPCExamples{""},
 [](const RPCMethod&,const JSONRPCRequest& request)->UniValue{
  auto& manager=EnsureAnyChainman(request.context);LOCK(cs_main);RequireNative(manager);auto& tip=Tip(manager);
  const auto points=request.params[0].isNull()?96:request.params[0].getInt<int64_t>();
  const auto span=request.params[1].isNull()?86400:request.params[1].getInt<int64_t>();
  const auto window=request.params[2].isNull()?600:request.params[2].getInt<int64_t>();
  if(points<2||points>256||span<60||span>604800||window<30||window>86400)throw JSONRPCError(RPC_INVALID_PARAMETER,"Bounded metrics window required");
  struct Saved {const Chainstate* chainstate{};uint256 tip,genesis;int64_t points{},span{},window{};UniValue value;};
  static Saved saved;auto& active=manager.ActiveChainstate();const auto genesis=manager.GetConsensus().hashGenesisBlock;
  if(saved.chainstate==&active&&saved.genesis==genesis&&saved.tip==tip.GetBlockHash()&&saved.points==points&&saved.span==span&&saved.window==window)return saved.value;
  const auto history=ReadOwnHistory(manager);const auto ledger=ReadRpcAuditLedger(manager,history,tip);
  if(!ledger)throw JSONRPCError(RPC_MISC_ERROR,"Authenticated network history held");
  try{
    const auto& budget=*manager.m_options.pgn_candidate_science_budget;
    const auto range=ReadChainRangePolicy(active.CoinsTip(),tip,history.archive,budget.schedule.archive,budget.policy);
    if(!range.policy)throw std::runtime_error("Authenticated range domain unavailable");
    std::optional<pgn::discussion::NativeHourlyHistory> hourly_history;
    const auto activation=ConfiguredNativeHourlyMerit(genesis);
    if(activation&&(activation->genesis!=genesis||activation->median_time<0||activation->median_time%3600))
        throw std::runtime_error("Invalid hourly target activation");
    if(activation&&tip.GetMedianTimePast()>=activation->median_time){
        const auto checked=pgn::discussion::ReadNativeHourlyHistory(active.CoinsTip(),tip,*range.policy,history.archive,
            budget.policy,budget.schedule,budget.signature,pgn::discussion::complete_return_detail::RpcHourlyReplayCache(),
            ReplayCacheStorage::MemoryOnly);
        if(!checked.history)throw std::runtime_error("Authenticated hourly target history unavailable");
        hourly_history=checked.history;
    }
    auto value=NativeNetworkMetrics(*ledger,tip,NativeParameterController(*manager.GetConsensus().pgn_native_proof),unsigned(points),span,window,
        &range.policy->Definition(),hourly_history?&*hourly_history:nullptr);
   saved={&active,tip.GetBlockHash(),genesis,points,span,window,value};return value;
  }catch(const std::exception& error){throw JSONRPCError(RPC_MISC_ERROR,error.what());}
 }};
}

}
std::shared_ptr<const pgn::core::NativeLeaderboardSnapshot>
pgn::core::ReadNativeSocialIdentitySnapshot(ChainstateManager& manager){return ReadLeaderboardSnapshot(manager,std::nullopt);}
void RegisterPgnNativeRPCCommands(CRPCTable& table){
 static const CRPCCommand profile_leaderboard{"social",&getpgnprofileleaderboard};
 table.appendCommand(profile_leaderboard.name,&profile_leaderboard);
 static const CRPCCommand report_deposits{"mining", &checkpgnreportdeposits};
 table.appendCommand(report_deposits.name, &report_deposits);
 static const CRPCCommand lease_authorities{"hidden", &getpgnleaseauthorities};
 static const CRPCCommand verify_epoch_lease{"hidden", &pgnverifyepochlease};
 table.appendCommand(lease_authorities.name, &lease_authorities);
 table.appendCommand(verify_epoch_lease.name, &verify_epoch_lease);
 static const CRPCCommand commands[]{{"hidden",&pgnpreviewauditcandidate},{"hidden",&pgnpreviewticketlane},{"mining",&getpgnstate},{"mining",&getpgncoverage},{"mining",&getpgnticketrequest},{"mining",&getpgnbootstraptemplate},{"mining",&getpgnscientificwork},{"mining",&getpgnscientifictemplate},{"mining",&getpgnreportcommit},{"mining",&getpgnreports},{"mining",&getpgnauditevent},{"mining",&getpgngoldticketplan},{"mining",&getpgngoldauditseed},{"mining",&getpgngoldauditdraw},{"mining",&getpgngoldauditdraws},{"mining",&getpgngoldpriordraw},{"mining",&getpgnduepayments},{"mining",&getpgngoldreportanchor},{"mining",&pgnpreviewearlyaudit},{"mining",&pgnpreviewgoldauditstatement},{"mining",&getpgncompactreceipts},{"mining",&getpgnrosetteclaims},{"mining",&getpgnauditstate},{"mining",&getpgnauditpaymentstate},{"mining",&getpgnauditactivity},{"mining",&getpgnparticipants},{"mining",&getpgnleaderboard},{"mining",&getpgnworkdutystatus},{"mining",&getpgnnetworkmetrics},{"mining",&getpgnworkview},{"mining",&getpgnticketatlas}};
 for(const auto& command:commands)table.appendCommand(command.name,&command);
}
