// Included in pgn_native.cpp after its authenticated snapshot helpers, inside
// the existing anonymous namespace. No consensus caller or new global service.
std::span<const uint8_t> ReadLeaderboardField(pgn::core::detail::Reader& reader, uint64_t bytes)
{
 if(bytes>reader.data.size()-reader.position)throw std::invalid_argument("Truncated accepted Gold record");
 const auto field=reader.data.subspan(reader.position,bytes);reader.position+=bytes;
 return field;
}
struct LeaderboardWinner {
 uint256 request;
 Digest report_root;
 std::pair<Integer,Integer> gap;
};
LeaderboardWinner ReadLeaderboardWinner(const CTransaction& coinbase, const EncodingLimits& limits)
{
 for(const auto& output:coinbase.vout){
  const auto& script=output.scriptPubKey;auto cursor=script.begin();opcodetype op;Bytes payload;
  if(!script.GetOp(cursor,op)||op!=OP_RETURN||!script.GetOp(cursor,op,payload)||
     !std::ranges::equal(payload,BlockScienceEnvelopeTag))continue;
  if(!script.GetOp(cursor,op,payload)||cursor!=script.end())break;
  pgn::core::detail::Reader reader{payload,limits};
  constexpr std::string_view membership_domain{"PGN/SCIENCE-BLOCK/2"};
  const bool membership=payload.size()>membership_domain.size()&&
      std::equal(membership_domain.begin(),membership_domain.end(),payload.begin());
  reader.domain(membership?membership_domain:"PGN/SCIENCE-BLOCK/1");
  const uint256 request{reader.digest()};
  const auto report_root=reader.digest();
  ReadLeaderboardField(reader,reader.count()); // signature
  if(membership){
   reader.digest(); // legacy root
   const auto count=reader.little(8);
   if(reader.little(8)>=count)break;
  }else{
   ReadLeaderboardField(reader,reader.count()); // segment
   reader.little(4);
  }
  const auto siblings=reader.count();
  if(siblings>(membership?64:32))break;
  ReadLeaderboardField(reader,siblings*32);
  if(!membership)reader.little(8);
  const auto proof=ReadLeaderboardField(reader,reader.count());
  if(reader.position!=payload.size())break;
  return {request,report_root,ReadCertifiedGap(proof,limits)};
 }
 throw std::invalid_argument("Accepted Gold block is missing its winning gap");
}
// The bindings of the whole branch may be given: one made later than the
// record never applies to it (LeaderboardOperatorAt).
void TallyLeaderboardGoldRecords(const std::vector<LeaderboardGoldRecord>& records,int32_t height,
                                 const LeaderboardBindings& bindings,LeaderboardGoldTotals& totals)
{
 for(const auto& record:records){
  auto& row=totals[LeaderboardOperatorAt(bindings,record.owner,record.identity_height)];
  auto& stats=row.rosettes;
  row.signing_scripts.emplace(record.owner.begin(),record.owner.end());
  row.last_activity_height=std::max(row.last_activity_height,height);
  stats.ObserveLargestGap(record.gap,record.merit);
  const auto increment=[&](size_t which){
   if(stats.counts[which]==std::numeric_limits<uint64_t>::max())throw std::overflow_error("Leaderboard counter exhausted");
   ++stats.counts[which];
  };
  increment(record.tier);
  if(record.q==MeritDecision::Meets)increment(0);
  else if(record.q==MeritDecision::Indeterminate)stats.complete[0]=false;
 }
}
std::vector<LeaderboardGoldRecord> ReadLeaderboardGoldRecords(ChainstateManager& manager,const VerifiedNativeRequestBlock& block,const CBlockIndex& anchor,
    const CCoinsView& history_view,const NativeRequestHistoryArchive& archive,const NativeBlockScienceBudget& budget,
    const NativeAuditLedger& ledger,const RosetteReports& reports,std::map<int32_t,ChainSciencePolicy>& policies)
{
 std::vector<LeaderboardGoldRecord> records;
 constexpr LogAccuracy accuracy{192,128};
 constexpr ArithmeticLimits arithmetic{1024,256,256};
 const EncodingLimits limits{0,budget.maximum_payload_bytes,32,0};
 const auto* parent=anchor.GetAncestor(block.Height()-1);
 if(!parent)throw std::runtime_error("Accepted Gold parent unavailable");
 const bool followups=NativeGoldFollowupsActive(manager.GetConsensus().hashGenesisBlock,*parent,budget);
 const GoldRosetteClaimBudget rosette_budget{budget.maximum_payload_bytes,budget.maximum_coinbase_outputs,
                                             budget.maximum_payload_bytes,budget.maximum_payload_bytes,followups};
 const auto& coinbase=*block.Coinbase();
 const auto owner=[&](const uint256& request)->const NativeReportAudit&{
  const auto report=ledger.find(request);
  if(report==ledger.end()||report->second.report.height>=block.Height())
   throw std::runtime_error("Accepted Gold report attribution unavailable");
  return report->second;
 };
 const auto tally=[&](const CScript& script,int32_t identity_height,
                      const std::pair<Integer,Integer>& record,size_t tier,const LogBounds& bounds){
  const auto gap=record.second.convert_to<uint64_t>();
  records.push_back({script,identity_height,gap,MeritOfLeaderboardGap(bounds,gap),uint8_t(tier),
                     CompareLeaderboardGap(bounds,record.second,Integer{40},Integer{1})});
 };
 const auto checkCanonical=[&]()EXCLUSIVE_LOCKS_REQUIRED(::cs_main){
  const auto* canonical=manager.ActiveChain()[anchor.nHeight];
  if(!canonical||canonical->GetBlockHash()!=anchor.GetBlockHash())
   throw std::runtime_error("Leaderboard snapshot reorganized during Gold projection");
 };
 std::optional due{DuePayments{}};
 if(PayableGapsKnown(GoldChainRulesFor(manager.GetConsensus().hashGenesisBlock),parent->GetBlockTime())){
  LOCK(cs_main);
  checkCanonical();
  due=PaidWithoutClaim(manager,*anchor.GetAncestor(block.Height()));
 }
 if(!due)throw std::runtime_error("Accepted Gold payments without a claim unavailable");
 for(const auto& row:due->rosettes)
  tally(row.owed.claim.recipient,block.Height(),{row.lower,row.gap},2+size_t(row.owed.claim.tier),naturalLogBounds(row.lower,accuracy,arithmetic));
 if(due->gold){ // this block pays a Gold the chain owed: it carries no proof and no claim
  tally(due->gold->owner,block.Height(),{due->gold->lower,due->gold->gap},1,naturalLogBounds(due->gold->lower,accuracy,arithmetic));
  return records;
 }
 // The archived coinbase is already authenticated against a script-valid
 // block. Read the public evidence fields without rerunning primality checks.
 const auto [request,report_root,winner]=ReadLeaderboardWinner(coinbase,limits);
 const auto winning_bounds=naturalLogBounds(winner.first,accuracy,arithmetic);
 const auto winning_claim=compact_gold_audit::ReadGoldClaim(coinbase,{budget.maximum_payload_bytes,1,budget.signature});
 if(winning_claim){
  if(winning_claim->request!=request)throw std::runtime_error("Accepted Gold winner request differs");
  tally(winning_claim->owner,block.Height(),winner,1,winning_bounds);
 }else{
  if(!followups||compact_gold_audit::HasGoldClaim(coinbase))
   throw std::runtime_error("Accepted Gold winner attribution unavailable");
  const auto& report=owner(request);
  if(report.details_root!=report_root||!NativeAuditReportQualified(ledger,report))
   throw std::runtime_error("Accepted Gold follow-up differs from its audited report");
  tally(report.owner,block.Height(),winner,1,winning_bounds);
 }
 const auto claims=ReadGoldRosetteOutputs(coinbase,rosette_budget);
 if(!claims)throw std::runtime_error("Accepted Gold rosette records unavailable");
 for(const auto& claim:*claims){
  const auto* found=RosetteReport(reports,claim,block.Height());
  if(!found)
   throw std::runtime_error("Accepted rosette report attribution unavailable");
  const auto& report=*found;
  const auto gold_height=report.report.height;
  const bool early=report.jobs.front()&&std::ranges::all_of(report.jobs,[&](const auto& job){
    return job&&job->passed_height==gold_height&&job->issued==report.jobs.front()->issued;
  });
  // The target that judged it: the one of the start of its ticket, or before that rule the one of its audit.
  const auto policy_height=report.ticket_start?*report.ticket_start:early?report.jobs.front()->issued-1:gold_height-1;
  auto cached=policies.find(policy_height);
  if(cached==policies.end()){
   LOCK(cs_main);
   checkCanonical();
   const auto* prior=anchor.GetAncestor(policy_height);
   if(!prior)throw std::runtime_error("Accepted Gold rosette target anchor unavailable");
   const auto resolved=ReadChainSciencePolicy(history_view,*prior,archive,budget.schedule.archive,budget.policy,
       &budget.schedule,&budget.signature,ReplayCacheStorage::MemoryOnly,&anchor);
   if(!resolved.policy)throw std::runtime_error("Accepted Gold rosette target unavailable");
   if(policies.size()>=64)policies.clear();
   cached=policies.emplace(policy_height,*resolved.policy).first;
  }
  const auto& policy=cached->second.Definition().evidence;
  const auto gap=ReadCertifiedGap(claim.evidence.scientific_bytes,limits);
  const auto bounds=naturalLogBounds(gap.first,accuracy,arithmetic);
  const bool same=policy.accuracy.fractional_bits==accuracy.fractional_bits&&policy.accuracy.series_terms==accuracy.series_terms;
  const auto target_bounds=same?bounds:naturalLogBounds(gap.first,policy.accuracy,policy.arithmetic);
  size_t tier=2;
  for(;tier<=4;++tier){
   const auto target=policy.target_numerator-Integer{tier-1}*policy.target_denominator;
   const auto result=CompareLeaderboardGap(target_bounds,gap.second,target,policy.target_denominator);
   if(result==MeritDecision::Meets)break;
   if(result==MeritDecision::Indeterminate)throw std::runtime_error("Accepted Gold rosette tier unavailable");
  }
  if(tier>4)throw std::runtime_error("Accepted Gold rosette claim below its original target");
  tally(report.owner,report.report.height,gap,tier,bounds);
 }
 return records;
}
std::shared_ptr<const NativeLeaderboardSnapshot> ReadLeaderboardSnapshot(ChainstateManager& manager,const std::optional<uint256>& expected,LeaderboardUTCWindow window={},bool allow_build=true){
 static LeaderboardSnapshotCache cache;
 static LeaderboardGoldRecordCache gold_records; // the single builder's own
 const auto checkExpected=[&](const CBlockIndex& tip){
  if(expected&&*expected!=tip.GetBlockHash())throw JSONRPCError(RPC_INVALID_PARAMETER,"Leaderboard snapshot reset: anchor is reorganized or no longer retained; restart pagination");
 };
 {
  LOCK(cs_main);RequireNative(manager);auto& tip=Tip(manager);
  if(auto hit=cache.Get(&manager.ActiveChainstate(),expected?*expected:tip.GetBlockHash(),manager.GetConsensus().hashGenesisBlock,manager.ActiveChain(),window))return hit;
  if(!allow_build)throw JSONRPCError(RPC_INVALID_PARAMETER,"Leaderboard snapshot reset: UTC window is no longer retained; start Today again");
  checkExpected(tip);
 }
 // Single flight for this read-only projection; never wait for this mutex
 // while holding cs_main. Other native RPC/mining paths do not acquire it.
 const auto single_builder=cache.Builder(std::chrono::seconds{3});
 if(!single_builder)throw JSONRPCError(RPC_MISC_ERROR,"Leaderboard is being prepared; ask again in a moment");
 // What an earlier start of this node worked out: read once, the builder's own.
 static bool kept_read{};
 static std::shared_ptr<const NativeLeaderboardSnapshot> kept_total;
 static std::optional<std::chrono::steady_clock::time_point> kept_written;
 const auto kept_path=manager.m_options.datadir/"pgn_leaderboard.dat";
 if(!kept_read){
  kept_read=true;
  if(auto kept=ReadKeptLeaderboard(kept_path,manager.GetConsensus().hashGenesisBlock,nullptr)){kept_total=std::move(kept->total);gold_records=std::move(kept->records);}
 }
 std::shared_ptr<const NativeAuditLedger> ledger;
 std::shared_ptr<const NativeLeaderboardSnapshot> previous;
 const CBlockIndex* anchor{};const void* state{};uint256 genesis;
 const NativeRequestHistoryArchive* archive{};RequestHistoryArchiveBudget archive_budget{};
 const NativeBlockScienceBudget* science_budget{};
 std::unique_ptr<LeaderboardHistoryAnchorView> history_view;
 {
  LOCK(cs_main);RequireNative(manager);anchor=&Tip(manager);
  state=&manager.ActiveChainstate();genesis=manager.GetConsensus().hashGenesisBlock;
  if(auto hit=cache.Get(state,expected?*expected:anchor->GetBlockHash(),genesis,manager.ActiveChain(),window))return hit;
  if(!allow_build)throw JSONRPCError(RPC_INVALID_PARAMETER,"Leaderboard snapshot reset: UTC window is no longer retained; start Today again");
  checkExpected(*anchor);
  const auto history=ReadOwnHistory(manager);archive=&history.archive;
  ledger=ReadRpcAuditLedger(manager,history,*anchor);
  if(!ledger)throw JSONRPCError(RPC_MISC_ERROR,"Authenticated leaderboard history unavailable");
  science_budget=&*manager.m_options.pgn_candidate_science_budget;
  archive_budget=science_budget->schedule.archive;
  history_view=LeaderboardHistoryAnchorView::Capture(manager.ActiveChainstate().CoinsTip(),*anchor);
  previous=cache.BeginBuild(state,genesis,manager.ActiveChain(),window);
  if(kept_total&&kept_total->height<=anchor->nHeight&&LeaderboardAnchorCanonical(*kept_total,manager.ActiveChain())&&
     (!previous||(!window.utc_start&&previous->window!=window)))previous=kept_total;
 }
 LeaderboardBindings bindings=previous?previous->bindings:LeaderboardBindings{};
 LeaderboardBindAuthority(bindings,*ledger);
 const bool gold=NativeArchiveFreeGold(genesis);
 const bool increment=previous&&(!gold||(previous->gold_public_records&&previous->window==window));
 LeaderboardGoldTotals gold_totals;
 if(gold&&increment)for(const auto& row:previous->rows)if(row.rosettes.largest_gap)
  gold_totals.emplace(row.operator_id,LeaderboardGoldRecords{row.rosettes,row.signing_scripts,row.last_activity_height});
 std::map<int32_t,ChainSciencePolicy> science_policies;
 std::optional<RosetteReports> rosette_reports;
 // What each block still owes this projection: its enrollments when no kept
 // projection has read them, its records when it stands in the window.
 const int32_t first=increment?previous->height+1:1,enrolled=previous?previous->height:0;
 struct Step{const CBlockIndex* index;bool enroll,gold;LeaderboardBlockRecords records;bool Load()const{return enroll||(gold&&!records);}};
 std::vector<Step> steps;
 for(const auto* index=anchor;index&&index->nHeight>=first;index=index->pprev){
  const bool in_window=gold&&(!window.utc_start||window.Contains(index->GetBlockTime()));
  if(index->nHeight<=enrolled&&!in_window)continue;
  steps.push_back({index,index->nHeight>enrolled,in_window,in_window?gold_records.Find(index->nHeight,index->GetBlockHash()):nullptr});
 }
 std::reverse(steps.begin(),steps.end());
 // Copy at most sixteen authenticated immutable coinbases while locked;
 // release cs_main before decoding enrollment JSON or allocating projection
 // maps. A cold/reorg rebuild scans once, direct children scan only the child,
 // another period only adds up the records already read.
 // No page/UI poll rescans a cached tip. Every chunk rechecks the same anchor.
 for(size_t begin=0,end=0;begin<steps.size();begin=end){
  std::map<int32_t,VerifiedNativeRequestBlock> blocks;
  size_t loads=0;
  for(;end<steps.size();++end)if(steps[end].Load()&&++loads>16)break;
  if(loads){
   LOCK(cs_main);
   const auto* canonical=manager.ActiveChain()[anchor->nHeight];
   if(state!=&manager.ActiveChainstate()||manager.GetConsensus().hashGenesisBlock!=genesis||!canonical||canonical->GetBlockHash()!=anchor->GetBlockHash())
    throw JSONRPCError(RPC_INVALID_PARAMETER,"Leaderboard snapshot reset: anchor was reorganized during projection");
   for(size_t at=begin;at<end;++at)if(steps[at].Load()){
    const auto loaded=archive->Load(*history_view,*anchor,steps[at].index->nHeight,archive_budget);
    if(!loaded.block)throw JSONRPCError(RPC_MISC_ERROR,"Authenticated leaderboard membership history unavailable");
    blocks.emplace(steps[at].index->nHeight,*loaded.block);
   }
  }
  for(size_t at=begin;at<end;++at){
   auto& step=steps[at];const auto height=step.index->nHeight;
   if(step.enroll)for(const auto& output:blocks.at(height).Coinbase()->vout){
   if(!IsNativeAuditScript(output.scriptPubKey))continue;
   const auto event=DecodeNativeAuditEnvelope(output.scriptPubKey);
   if(!event)throw JSONRPCError(RPC_MISC_ERROR,"Authenticated leaderboard event unavailable");
   if(event->action!=NativeAuditAction::Enroll)continue;
   UniValue body;if(!body.read(std::string{event->body.begin(),event->body.end()}))throw JSONRPCError(RPC_MISC_ERROR,"Leaderboard binding invalid");
   const auto script=ParseHex(body["signing_script"].get_str());
   const auto id=uint256::FromHex(body["operator_id"].get_str());
   const auto member=ledger->participants.find(script);
   // ReadRpcAuditLedger has already verified the native authority signatures
   // and event sequence. Match these exact authenticated branch bytes to it.
   if(!id||member==ledger->participants.end()||member->second.operator_id!=*id)throw JSONRPCError(RPC_MISC_ERROR,"Leaderboard binding provenance mismatch");
    LeaderboardBind(bindings,script,*id,height);
   }
   if(step.gold){
    try{
     if(!step.records){
      if(!rosette_reports)rosette_reports=RosetteReportsAt(*ledger,anchor->nHeight);
      step.records=std::make_shared<const std::vector<LeaderboardGoldRecord>>(ReadLeaderboardGoldRecords(manager,blocks.at(height),*anchor,
          *history_view,*archive,*science_budget,*ledger,*rosette_reports,science_policies));
      gold_records.Keep(height,step.index->GetBlockHash(),step.records);
     }
     TallyLeaderboardGoldRecords(*step.records,height,bindings,gold_totals);
    }catch(const std::exception& error){throw JSONRPCError(RPC_MISC_ERROR,error.what());}
   }
  }
 }
 std::shared_ptr<const NativeLeaderboardSnapshot> snapshot;
 try{snapshot=std::make_shared<const NativeLeaderboardSnapshot>(BuildNativeLeaderboard(*ledger,*anchor,genesis,state,
                   std::move(bindings),window,gold?&gold_totals:nullptr));}
 catch(const std::exception& error){throw JSONRPCError(RPC_MISC_ERROR,error.what());}
 {
  LOCK(cs_main);
  if(state!=&manager.ActiveChainstate()||!LeaderboardAnchorCanonical(*snapshot,manager.ActiveChain()))throw JSONRPCError(RPC_INVALID_PARAMETER,"Leaderboard snapshot reset: anchor was reorganized before publication");
  cache.Publish(snapshot,manager.ActiveChain());
 }
 if(gold&&!window.utc_start){
  // At most one write in twenty minutes: a start then reads the few blocks since. A failure only costs that reading.
  kept_total.reset();
  const auto now=std::chrono::steady_clock::now();
  if(!kept_written||now-*kept_written>=std::chrono::minutes{20}){
   kept_written=now;
   try{if(!WriteKeptLeaderboard(kept_path,PackKeptLeaderboard(*snapshot,gold_records)))LogWarning("The leaderboard could not be kept for the next start");}
   catch(const std::exception& error){LogWarning("The leaderboard could not be kept for the next start: %s",error.what());}
  }
 }
 return snapshot;
}
UniValue ActivityProfileLeaderboardPage(const NativeLeaderboardSnapshot& native,uint64_t offset,unsigned limit,
                                        const UniValue& expected_revision){
 if(!native.gold_public_records)throw JSONRPCError(RPC_INVALID_PARAMETER,"Gold activity history required");
 std::vector<std::string> operators;
 operators.reserve(native.rows.size());
 for(const auto& row:native.rows)operators.push_back(row.operator_id.GetHex());
 const auto profiles=pgn::social::ActivityProfiles(operators);
 std::string source="PGN/SOCIAL/ACTIVITY-PROJECTION/1\n";
 std::map<std::string,std::string> scripts;
 for(const auto& [id,script]:profiles){source+=id+script;scripts.emplace(ActivityProfileId(script).GetHex(),script);}
 const auto revision=pgn::social::identity::Hash(source);
 if((offset&&!expected_revision.isStr())||(!expected_revision.isNull()&&expected_revision.get_str()!=revision))
  throw JSONRPCError(RPC_INVALID_PARAMETER,"Activity profile attribution changed; refresh the leaderboard");
 auto page=profiles.empty()?NativeLeaderboardPage(native,offset,limit):
  NativeLeaderboardPage(ProjectGoldActivityProfiles(native,profiles,{}),offset,limit);
 page.pushKV("profile_revision",revision);
 page.pushKV("identity_attribution","opt_in_profiles_of_authenticated_native_operators");
 if(profiles.empty())return page;
 UniValue rows{UniValue::VARR};
 for(auto row:page["rows"].getValues()){
  const auto it=scripts.find(row["operator_id"].get_str());
  if(it!=scripts.end())row.pushKV("profile_script",it->second);
  rows.push_back(std::move(row));
 }
 page.pushKV("rows",std::move(rows));
 return page;
}
RPCMethod LeaderboardMethod(bool profiles){
 return RPCMethod{profiles?"getpgnprofileleaderboard":"getpgnleaderboard",
 "Read exact productive-operator statistics from authenticated native history at one tip. The profile view groups activity only after signed consent.",{
  {"offset",RPCArg::Type::NUM,RPCArg::Default{0},"First ranked operator"},
  {"limit",RPCArg::Type::NUM,RPCArg::Default{100},"Page size 1 through 100"},
  {"bestblockhash",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Retained canonical snapshot anchor for coherent continuation; reorganization or eviction requires restart"},
  {"period",RPCArg::Type::STR,RPCArg::Default{"total"},"total, today_utc, hour_utc, week_utc or month_utc; calendar windows use canonical block-header timestamps and Monday weeks"},
  {"utc_start",RPCArg::Type::NUM,RPCArg::Optional::OMITTED,"Returned calendar start required with fixed-anchor continuation; interval [utc_start,utc_end)"},
  {"profile_revision",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Returned attribution revision required for profile page continuations"}},
 RPCResult{RPCResult::Type::OBJ,"","Native leaderboard snapshot",{
  {RPCResult::Type::STR,"schema","PGN_LEADERBOARD_V1"},
  {RPCResult::Type::STR_HEX,"genesis","Native genesis"},{RPCResult::Type::STR_HEX,"bestblockhash","Exact snapshot tip"},
  {RPCResult::Type::NUM,"height","Snapshot height"},{RPCResult::Type::NUM,"total","Productive operator count"},
  {RPCResult::Type::ARR,"rows","Ranked operators",{{RPCResult::Type::OBJ,"","Operator",{
   {RPCResult::Type::STR_HEX,"operator_id","Native historical operator identity"},
   {RPCResult::Type::STR,"tickets_reported","Exact confirmed report count"},
   {RPCResult::Type::STR,"tickets_validated","Exact natively qualified report count"},
   {RPCResult::Type::STR,"audits_finalized_valid","Exact passed eligible audit-job count"},
   {RPCResult::Type::STR,"validated_search_positions","Exact sum of qualified report range lengths"},
   {RPCResult::Type::OBJ_DYN,"rosettes","Unique disclosed discoveries from qualified reports, not coin payments",{
    {RPCResult::Type::ELISION,"","Q/G/S/B/R counters are exact decimal strings only when complete; missing data never becomes zero"}}}}}}}}},RPCExamples{""},
 [profiles](const RPCMethod&,const JSONRPCRequest& request)->UniValue{
  const auto offset=request.params[0].isNull()?0:request.params[0].getInt<int64_t>();
  const auto limit=request.params[1].isNull()?100:request.params[1].getInt<int64_t>();
  if(offset<0||limit<1||limit>100)throw JSONRPCError(RPC_INVALID_PARAMETER,"Leaderboard offset>=0 and limit 1 through 100 required");
  std::optional<uint256> expected;
  if(!request.params[2].isNull()){
   const auto text=request.params[2].get_str();expected=uint256::FromHex(text);
   if(!expected||expected->GetHex()!=text)throw JSONRPCError(RPC_INVALID_PARAMETER,"Canonical snapshot tip required");
  }
  const auto period=request.params[3].isNull()?std::string{"total"}:request.params[3].get_str();
  const auto calendar=ParseLeaderboardPeriod(period);
  if(period!="total"&&!calendar)throw JSONRPCError(RPC_INVALID_PARAMETER,"Unsupported leaderboard UTC period");
  LeaderboardUTCWindow window;bool allow_build=true;
  if(calendar){
   LeaderboardUTCWindow current;
   try{current=LeaderboardUTCWindow::At(*calendar,GetTime());}
   catch(const std::exception& error){throw JSONRPCError(RPC_INVALID_PARAMETER,error.what());}
   if((expected||offset>0)&&request.params[4].isNull())throw JSONRPCError(RPC_INVALID_PARAMETER,"Calendar continuation requires fixed anchor and utc_start");
   if(offset>0&&!expected)throw JSONRPCError(RPC_INVALID_PARAMETER,"Calendar continuation requires fixed anchor and utc_start");
   try{window=request.params[4].isNull()?current:LeaderboardUTCWindow::FromStart(request.params[4].getInt<int64_t>(),*calendar);}
   catch(const std::exception& error){throw JSONRPCError(RPC_INVALID_PARAMETER,error.what());}
   if(!expected&&window!=current)throw JSONRPCError(RPC_INVALID_PARAMETER,"A new request must use the current UTC calendar interval");
   allow_build=window==current; // Historical continuation only if already retained.
  }else if(!request.params[4].isNull())throw JSONRPCError(RPC_INVALID_PARAMETER,"Total has no UTC interval");
  const auto snapshot=ReadLeaderboardSnapshot(EnsureAnyChainman(request.context),expected,window,allow_build);
  if(profiles)return ActivityProfileLeaderboardPage(*snapshot,uint64_t(offset),unsigned(limit),request.params[5]);
  if(!request.params[5].isNull())throw JSONRPCError(RPC_INVALID_PARAMETER,"Profile revision requires the profile view");
  return NativeLeaderboardPage(*snapshot,uint64_t(offset),unsigned(limit));
 }};
}
RPCMethod getpgnleaderboard(){return LeaderboardMethod(false);}
RPCMethod getpgnprofileleaderboard(){return LeaderboardMethod(true);}
