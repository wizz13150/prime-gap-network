RPCMethod pgnpreviewticketlane()
{
    return RPCMethod{"pgnpreviewticketlane", "Resolve one authenticated range from the Gold-anchored ticket plan.", {
        {"anchor",RPCArg::Type::STR_HEX,RPCArg::Optional::NO,"Canonical Gold block hash"},
        {"plan_witness",RPCArg::Type::STR_HEX,RPCArg::Optional::NO,"Native canonical ticket plan witness, empty to use retained proof"},
        {"actor",RPCArg::Type::STR_HEX,RPCArg::Optional::NO,"Exact actor script"},
        {"round",RPCArg::Type::NUM,RPCArg::Optional::NO,"Round index"},
        {"report_root",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Optional local report commitment"},
        {"signature",RPCArg::Type::STR,RPCArg::Optional::OMITTED,"Optional local BIP322 signature"},
        {"batch_witness",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Optional signed report batch, empty to use retained proof"},
        {"batch_anchor",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Optional Gold containing the batch commitment"},
        {"audit_witness",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Optional detached audit replay witness"},
        {"engine_contract",RPCArg::Type::BOOL,RPCArg::Optional::OMITTED,"Include the active scientific target"},
        {"expected_head",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Require an exact ready chain tip"},
        {"genesis_audit_quotes",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Two signed audit nonces for an initial lane report"},
        {"accepted_gold_report",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Resolve work for a report in this accepted Gold block"},
        {"assigned_ticket",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"An issuer's signed assignment to the wallet"},
        {"lease_ordinal",RPCArg::Type::NUM,RPCArg::Optional::OMITTED,"Unsigned quote for an active epoch issuer"},
        {"branch_availability",RPCArg::Type::BOOL,RPCArg::Optional::OMITTED,"Opt in to exact-head V4 branch availability for an unsigned quote"}},
        RPCResult{RPCResult::Type::OBJ,"","Verified range",{
            {RPCResult::Type::STR_HEX,"genesis","Native genesis"},
            {RPCResult::Type::STR_HEX,"verified_head",true,"Exact ready tip used in this operation"},
            {RPCResult::Type::STR_HEX,"verified_report_block",true,"Exact accepted Gold report anchor"},
            {RPCResult::Type::NUM,"verified_height",true,"Exact ready tip height used in this operation"},
            {RPCResult::Type::STR_HEX,"anchor","Gold anchor"},
            {RPCResult::Type::STR_HEX,"request_id","Derived work identity"},
            {RPCResult::Type::STR_HEX,"ticket_id","Derived ticket identity"},
            {RPCResult::Type::STR_HEX,"ticket","Wire identity for the computed report"},
            {RPCResult::Type::STR,"range","Range number"},
            {RPCResult::Type::BOOL,"branch_availability",true,"Exact-head V4 branch availability was requested and verified"},
            {RPCResult::Type::STR_HEX,"late_qualified_block",true,"Canonical certification after the Work epoch checkpoint on this head"},
            {RPCResult::Type::STR_HEX,"published_gold_block",true,"Canonical Gold publication for this range on the exact quoted head"},
            {RPCResult::Type::NUM,"qualified_ordinal",true,"Unsigned V4 quote for a range already qualified at the epoch checkpoint"},
            {RPCResult::Type::STR,"start","Inclusive range start"},
            {RPCResult::Type::STR,"end","Exclusive range end"},
            {RPCResult::Type::STR,"target_numerator",true,"Exact native target numerator"},
            {RPCResult::Type::STR,"target_denominator",true,"Exact native target denominator"},
            {RPCResult::Type::STR_HEX,"report_id",true,"Exact planned report identity"},
            {RPCResult::Type::STR,"challenge",true,"Report signing challenge"},
            {RPCResult::Type::BOOL,"signature_verified",true,"Read-only signature verification"},
            {RPCResult::Type::STR_HEX,"batch_commitment",true,"Candidate batch commitment at this parent"},
            {RPCResult::Type::NUM,"batch_count",true,"Number of distinct checked report proofs"},
            {RPCResult::Type::BOOL,"batch_anchor_verified",true,"Batch commitment matches the authenticated Gold"},
            {RPCResult::Type::STR_HEX,"committed_report_root",true,"Report committed by the authenticated batch"},
            {RPCResult::Type::STR_HEX,"audit_seed",true,"Later canonical seed, when available"},
            {RPCResult::Type::BOOL,"audit_verified_in_preview",true,"Detached audit replay verified"},
            {RPCResult::Type::ARR,"audit_slots",true,"Two exact sets of audit ranges",{
                {RPCResult::Type::ARR,"slot","Five partitions",{
                    {RPCResult::Type::OBJ,"partition","Exact audit range",{
                        {RPCResult::Type::NUM,"index","Partition index"},
                        {RPCResult::Type::STR,"start","Inclusive start"},
                        {RPCResult::Type::STR,"end","Exclusive end"}}}}}}}}},
        RPCExamples{""}, [](const RPCMethod&,const JSONRPCRequest& request)->UniValue {
            using namespace pgn::core::audit_opening_candidate;
            auto& manager=EnsureAnyChainman(request.context);
            LOCK(cs_main);
            RequireNative(manager);
            const auto& tip=Tip(manager);
            const auto& chain=manager.GetConsensus().hashGenesisBlock;
            if(NativeArchiveFreeGold(chain) && (!request.params[6].isNull() ||
                !request.params[7].isNull() || !request.params[8].isNull()))
                throw JSONRPCError(RPC_INVALID_PARAMETER,"Gold uses embedded audit proofs only");
            const bool require_head=!request.params[10].isNull();
            const bool branch_availability=!request.params[15].isNull() && request.params[15].get_bool();
            if (branch_availability && (!NativeArchiveFreeGold(chain) || !require_head || request.params[14].isNull() ||
                !request.params[4].isNull() || !request.params[5].isNull() || !request.params[11].isNull() ||
                !request.params[12].isNull() || !request.params[13].isNull()))
                throw JSONRPCError(RPC_INVALID_PARAMETER,"Branch availability requires an exact-head unsigned Work epoch quote");
            const auto text=request.params[0].get_str();
            const auto hash=uint256::FromHex(text);
            if(!hash||hash->GetHex()!=text)
                throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected a canonical Gold hash");
            const auto& bootstrap=manager.m_options.pgn_candidate_bootstrap_budget;
            const bool genesis_plan=bootstrap&&bootstrap->gold_only&&*hash==chain;
            const bool genesis_head=genesis_plan&&tip.nHeight==0&&tip.GetBlockHash()==chain;
            if(require_head&&(request.params[10].get_str()!=tip.GetBlockHash().GetHex()||
               !manager.m_best_header||manager.m_best_header->nHeight!=tip.nHeight||
               (!genesis_head&&manager.IsInitialBlockDownload())))
                throw JSONRPCError(RPC_VERIFY_ERROR,"Expected ready chain tip is unavailable");
            if(!genesis_plan&&!NativeArchiveFreeGold(chain)&&!CompactAuditOpeningActive(chain,tip))
                throw JSONRPCError(RPC_INVALID_PARAMETER,"Private Gold coordination preview is inactive");
            const auto* anchor=manager.m_blockman.LookupBlockIndex(*hash);
            if(!anchor||tip.GetAncestor(anchor->nHeight)!=anchor||!anchor->IsValid(BLOCK_VALID_SCRIPTS))
                throw JSONRPCError(RPC_INVALID_PARAMETER,"Gold anchor is unavailable on this verified branch");
            const auto history=ReadOwnHistory(manager);
            const auto& view=manager.ActiveChainstate().CoinsTip();
            const auto& budget=*manager.m_options.pgn_candidate_science_budget;
            const auto& genesis=manager.GetParams().GenesisBlock();
            const auto block=genesis_plan?std::optional<VerifiedNativeRequestBlock>{}:
                ReadGoldCoinbase(view,tip,anchor->nHeight,history.archive,budget.schedule.archive);
            if(!genesis_plan&&!block)
                throw JSONRPCError(RPC_INVALID_PARAMETER,"Gold anchor is unavailable on this verified branch");
            const auto policy=ReadChainRangePolicy(view,tip,history.archive,budget.schedule.archive,budget.policy);
            if(!policy.policy)throw JSONRPCError(RPC_MISC_ERROR,"Native range policy unavailable");
            const auto& definition=policy.policy->Definition();
            if(definition.slots>std::numeric_limits<uint64_t>::max())
                throw JSONRPCError(RPC_MISC_ERROR,"Range domain cannot be encoded by the plan");
            const auto script=[](const UniValue& value){
                const auto text=value.get_str();
                const auto bytes=ParseHex(text);
                if(bytes.empty()||HexStr(bytes)!=text)
                    throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected an exact actor script");
                return CScript{bytes.begin(),bytes.end()};
            };
            const CBlockIndex* assignment_parent=&tip;
            const CBlockIndex* report_block=nullptr;
            if (!request.params[12].isNull()) {
                if (!NativeArchiveFreeGold(chain) || !require_head || !request.params[4].isNull() ||
                    !request.params[5].isNull() || !request.params[11].isNull())
                    throw JSONRPCError(RPC_INVALID_PARAMETER,"Historical audit work requires a read-only Gold report lookup");
                const auto encoded=request.params[12].get_str();
                const auto hash=uint256::FromHex(encoded);
                report_block=hash&&hash->GetHex()==encoded?manager.m_blockman.LookupBlockIndex(*hash):nullptr;
                if (!report_block || !report_block->pprev || tip.GetAncestor(report_block->nHeight)!=report_block ||
                    !report_block->IsValid(BLOCK_VALID_SCRIPTS))
                    throw JSONRPCError(RPC_VERIFY_ERROR,"Gold report is outside the verified branch");
                const auto stored=history.archive.Load(view,tip,report_block->nHeight,budget.schedule.archive).block;
                if (!stored || !stored->Coinbase() || stored->Block()!=*hash ||
                    !compact_gold_audit::ReadReportBatchRoot(*stored->Coinbase()))
                    throw JSONRPCError(RPC_VERIFY_ERROR,"Gold block has no authenticated reports");
                assignment_parent=report_block->pprev;
            }
            const auto wire=request.params[1].get_str();
            const auto& coinbase=genesis_plan?*genesis.vtx.front():*block->Coinbase();
            const auto tag=genesis_plan?GENESIS_TICKET_LANE_PLAN_TAG:TICKET_LANE_PLAN_TAG;
            const auto commitment=ReadAuditOpeningCoinbaseCommitment(coinbase,tag);
            if(!commitment)throw JSONRPCError(RPC_VERIFY_ERROR,"Gold has no canonical ticket plan commitment");
            if(wire.size()>2*CompactAuditOpeningMaxBytes||(!wire.empty()&&!IsHex(wire)))
                throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected a bounded ticket plan witness");
            std::optional<TicketLanePlan> plan;
            std::optional<Bytes> raw;
            if(NativeArchiveFreeGold(chain)){
                plan=compact_gold_audit::ReadEmbeddedTicketPlan(coinbase,budget.signature,
                    genesis_plan?compact_gold_audit::GenesisPlanTag:compact_gold_audit::SuccessorPlanTag);
                if(!plan)throw JSONRPCError(RPC_VERIFY_ERROR,"Gold has no embedded ticket plan");
                if(!wire.empty()){
                    DataStream canonical;
                    canonical<<*plan;
                    const auto* bytes=reinterpret_cast<const unsigned char*>(canonical.data());
                    if(HexStr(std::span{bytes,canonical.size()})!=wire)
                        throw JSONRPCError(RPC_INVALID_PARAMETER,"Ticket plan differs from Gold");
                }
            }else{
                raw=wire.empty()?history.archive.LoadCompactAuditOpenings(chain,*commitment)
                                           :std::optional{ParseHex(wire)};
                if(!raw)throw JSONRPCError(RPC_VERIFY_ERROR,"Gold ticket plan witness unavailable");
                plan=DecodeTicketLanePlan(*raw,CompactAuditOpeningMaxBytes);
                if((!wire.empty()&&HexStr(*raw)!=wire)||!plan)
                    throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected a canonical ticket plan witness");
            }
            const auto range_end=definition.slots.convert_to<uint64_t>();
            const auto lanes=genesis_plan?VerifiedTicketLanes::VerifyGenesis(tip,genesis,chain,*plan,range_end):
                VerifiedTicketLanes::Verify(view,tip,*block,*plan,range_end);
            if(!lanes)
                throw JSONRPCError(RPC_VERIFY_ERROR,"Plan differs from the canonical Gold commitment");
            if(request.params[7].isNull()&&assignment_parent->nHeight>=lanes->LastReportHeight())
                throw JSONRPCError(RPC_VERIFY_ERROR,"The canonical Gold ticket plan has expired");
            const auto actor=script(request.params[2]);
            const auto round=request.params[3].getInt<uint32_t>();
            std::optional<compact_gold_audit::GoldClaimLease> lease;
            if (!request.params[13].isNull()) {
                const auto encoded = request.params[13].get_str();
                if (!UsesGoldTestnet(chain) || encoded.empty() || !IsHex(encoded) ||
                    encoded.size() > 2 * (compact_gold_audit::GoldClaimLeaseOverhead + budget.signature.script_bytes + budget.signature.signature_bytes))
                    throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected a bounded native ticket assignment");
                const auto bytes = ParseHex(encoded);
                if (HexStr(bytes) != encoded) throw JSONRPCError(RPC_INVALID_PARAMETER,"Noncanonical ticket assignment");
                try {
                    DataStream stream{std::as_bytes(std::span{bytes})};
                    lease = compact_gold_audit::ReadGoldClaimLease(stream,budget.signature);
                    if (!stream.empty()) throw JSONRPCError(RPC_INVALID_PARAMETER,"Trailing ticket assignment data");
                } catch (const std::ios_base::failure&) {
                    throw JSONRPCError(RPC_INVALID_PARAMETER,"Invalid ticket assignment");
                }
            }
            // Issuer-free chains: the assignment is the owner's own reservation. It names
            // the genesis identity, not an issuer epoch, and no lease policy is read.
            const auto rules = pgn::core::GoldChainRulesFor(chain);
            const bool self_lease = rules.SelfReservation() && lease.has_value();
            const bool scoped_assignment = lease && lease->epoch && !self_lease;
            const bool epoch_quote = !request.params[14].isNull();
            if (self_lease && epoch_quote)
                throw JSONRPCError(RPC_INVALID_PARAMETER,"A self reservation has no issuer quote");
            if (NativeArchiveFreeGold(chain) && !scoped_assignment && !epoch_quote) {
                const auto current=compact_gold_audit::GoldPlanHeightAt(view,tip,*assignment_parent,chain);
                const auto* prior=current?compact_gold_audit::PreviousGoldPlanParent(*assignment_parent,*current):nullptr;
                if (current!=std::optional{anchor->nHeight} && (!prior ||
                    compact_gold_audit::GoldPlanHeightAt(view,tip,*prior,chain)!=std::optional{anchor->nHeight}))
                    throw JSONRPCError(RPC_VERIFY_ERROR,report_block?"Ticket plan was not active at the report parent":
                        "Ticket plan is no longer active at this tip");
            }
            const auto leases = rules.SelfReservation() ? compact_gold_audit::GoldLeasePolicyState{true, {}}
                : scoped_assignment
                ? compact_gold_audit::ReadGoldLeasePolicyByIdentityAt(view,tip,*assignment_parent,lease->epoch->identity,
                    history.archive,*policy.policy,budget.schedule.archive,budget.signature)
                : compact_gold_audit::ReadGoldLeasePolicyAt(view,tip,*assignment_parent,history.archive,
                    *policy.policy,budget.schedule.archive,budget.signature);
            if (!leases.available) throw JSONRPCError(RPC_VERIFY_ERROR,"Gold lease history is unavailable");
            const auto* epoch_policy = leases.Policy();
            if (epoch_policy && epoch_policy->epoch.anchor != *hash) epoch_policy = nullptr;
            if (epoch_policy && !epoch_policy->Authorizes(lanes->Actors()))
                throw JSONRPCError(RPC_VERIFY_ERROR, "Legacy Gold handover authority is invalid");
            std::optional<uint64_t> range;
            std::optional<uint64_t> qualified_ordinal;
            std::optional<uint256> late_qualified_block;
            if (self_lease) {
                range = lease->epoch ? std::optional{lease->epoch->ordinal} : std::nullopt;
                if (!range || *range >= range_end || round != 0 ||
                    !compact_gold_audit::GoldSelfWindowAdmits(view, chain, tip, lanes->FirstOrdinaryRange(),
                        rules, *range) ||
                    !compact_gold_audit::VerifyGoldSelfReservation(chain, rules, lanes->RequestIdentity(*range), *range,
                        actor, *lease, budget.signature))
                    throw JSONRPCError(RPC_VERIFY_ERROR,"Self reservation rejected");
            } else if (scoped_assignment) {
                if (!epoch_policy || lease->epoch->identity != epoch_policy->epoch.identity ||
                    lease->epoch->ordinal / epoch_policy->epoch.lanes != round || epoch_quote)
                    throw JSONRPCError(RPC_VERIFY_ERROR,"Ticket assignment epoch rejected");
                const auto verified = compact_gold_audit::VerifyGoldEpochLease(epoch_policy->epoch, *lanes,
                    lease->epoch->ordinal, actor, *lease, range_end, budget.signature);
                if (!verified) throw JSONRPCError(RPC_VERIFY_ERROR,"Ticket assignment signature rejected");
                range = verified->range;
            } else if (epoch_quote) {
                const auto ordinal = request.params[14].getInt<uint64_t>();
                if (report_block || lease || !epoch_policy || epoch_policy->epoch.anchor != *hash ||
                    !epoch_policy->epoch.Owns(actor, ordinal) || ordinal / epoch_policy->epoch.lanes != round)
                    throw JSONRPCError(RPC_VERIFY_ERROR,"Ticket quote is outside the active issuer epoch");
                if (branch_availability && !epoch_policy->epoch.end_range_68)
                    throw JSONRPCError(RPC_INVALID_PARAMETER,"Branch availability requires a bounded V4 Work epoch");
                range = compact_gold_audit::GoldEpochRange(epoch_policy->epoch, *lanes, ordinal, actor);
                if (range && epoch_policy->epoch.end_range_68) {
                    if (!require_head)
                        throw JSONRPCError(RPC_INVALID_PARAMETER,"V4 Work quotes require the exact ready head");
                    const auto qualified=view.GetPgnFact(compact_gold_audit::EarlyGoldAuditRangeKey(chain,*range));
                    if (qualified) {
                        const auto exact=view.GetPgnFact(compact_gold_audit::EarlyGoldAuditRequestKey(chain,lanes->RequestIdentity(*range)));
                        if (!exact || exact->work!=qualified->work || exact->block!=qualified->block)
                            throw JSONRPCError(RPC_VERIFY_ERROR,"Certified ticket range differs from the exact Work request");
                        const auto* checkpoint=manager.m_blockman.LookupBlockIndex(epoch_policy->epoch.checkpoint);
                        if (!checkpoint || tip.GetAncestor(checkpoint->nHeight)!=checkpoint)
                            throw JSONRPCError(RPC_VERIFY_ERROR,"Work epoch checkpoint is unavailable");
                        const auto* certification=manager.m_blockman.LookupBlockIndex(qualified->block);
                        // This qualification remains on every branch retaining the active epoch.
                        if (certification && checkpoint->GetAncestor(certification->nHeight)==certification)
                            qualified_ordinal=ordinal;
                        else if (branch_availability && certification && tip.GetAncestor(certification->nHeight)==certification)
                            late_qualified_block=qualified->block;
                        else
                            throw JSONRPCError(RPC_VERIFY_ERROR,"Ticket range qualified after the Work epoch checkpoint");
                    }
                }
            } else {
                range = lanes->Range(lease ? lease->issuer : actor,round);
                if (!range) throw JSONRPCError(RPC_INVALID_PARAMETER,"Actor or round is absent from the anchored plan");
                if (lease) {
                    const auto request_id = lanes->RequestIdentity(*range);
                    if ((epoch_policy && !epoch_policy->AllowsLegacyLease(
                            request_id, *lease, lanes->LaneIndex(lease->issuer))) ||
                        !VerifyGoldTicketAssignment(chain,*hash,range_end,lanes->Actors(),
                            {request_id,*range,lease->deadline,actor,lease->issuer,lease->generation},
                            lease->signature,budget.signature))
                        throw JSONRPCError(RPC_VERIFY_ERROR,"Ticket assignment signature rejected");
                }
            }
            if (!range) throw JSONRPCError(RPC_VERIFY_ERROR,"The epoch ticket range is unavailable");
            const Integer start=TicketRangeStart(definition,*range);
            Integer end=start+definition.width;
            if(definition.limit&&end>*definition.limit)end=*definition.limit;
            UniValue result{UniValue::VOBJ};
            result.pushKV("genesis",chain.GetHex());
            if(require_head){
                result.pushKV("verified_head",tip.GetBlockHash().GetHex());
                result.pushKV("verified_height",tip.nHeight);
            }
            if (report_block) result.pushKV("verified_report_block",report_block->GetBlockHash().GetHex());
            result.pushKV("anchor",anchor->GetBlockHash().GetHex());
            result.pushKV("request_id",lanes->RequestIdentity(*range).GetHex());
            const auto ticket=lanes->TicketIdentity(*range);
            result.pushKV("ticket_id",ticket.GetHex());
            result.pushKV("ticket",HexStr(std::span{ticket.begin(),ticket.size()}));
            result.pushKV("range",std::to_string(*range));
            if (require_head && NativeArchiveFreeGold(chain) && !report_block && !lease &&
                request.params[4].isNull() && request.params[5].isNull() &&
                request.params[8].isNull() && request.params[11].isNull()) {
                const auto claim=view.GetPgnFact(compact_gold_audit::GoldPhysicalClaimKey(chain,*range));
                if (claim) {
                    const auto* published=manager.m_blockman.LookupBlockIndex(claim->block);
                    if (!published || tip.GetAncestor(published->nHeight)!=published)
                        throw JSONRPCError(RPC_VERIFY_ERROR,"Published Gold range is unavailable on the exact Work branch");
                    result.pushKV("published_gold_block",claim->block.GetHex());
                }
            }
            if (qualified_ordinal) result.pushKV("qualified_ordinal",*qualified_ordinal);
            if (branch_availability) result.pushKV("branch_availability",true);
            if (late_qualified_block) result.pushKV("late_qualified_block",late_qualified_block->GetHex());
            result.pushKV("start",start.convert_to<std::string>());
            result.pushKV("end",end.convert_to<std::string>());
            const auto publish_partitions=[&](const auto& groups){
                UniValue slots{UniValue::VARR};
                for(const auto& partitions:groups){
                    UniValue slot{UniValue::VARR};
                    for(const auto partition:partitions){
                        UniValue item{UniValue::VOBJ};
                        item.pushKV("index",uint64_t{partition});
                        const Integer low=start+(end-start)*partition/100;
                        const Integer high=start+(end-start)*(partition+1)/100;
                        item.pushKV("start",low.convert_to<std::string>());
                        item.pushKV("end",high.convert_to<std::string>());
                        slot.push_back(item);
                    }
                    slots.push_back(slot);
                }
                result.pushKV("audit_slots",slots);
            };
            const bool quoted_audit=!request.params[11].isNull();
            if(quoted_audit&&(!genesis_plan||request.params[4].isNull()||request.params[5].isNull()||
                !request.params[6].isNull()||!request.params[7].isNull()||!request.params[8].isNull()))
                throw JSONRPCError(RPC_INVALID_PARAMETER,"Genesis audit quotes require one signed initial lane report");
            if(!request.params[9].isNull()&&request.params[9].get_bool()){
                // The target a miner sees in its range is the one it is paid at: that of the start of its ticket
                // from the height of gold_ticket_target.h, that of its anchor before.
                const auto* seen=lease&&TicketTargetActive(rules,tip.nHeight+1)
                    ? &compact_gold_audit::GoldTicketStart(tip,chain.GetHex(),lease->deadline) : assignment_parent;
                const auto science=ReadChainSciencePolicy(view,*seen,history.archive,budget.schedule.archive,budget.policy,
                    &budget.schedule,&budget.signature,ReplayCacheStorage::MemoryOnly,&tip);
                if(!science.policy)throw JSONRPCError(RPC_MISC_ERROR,"Native scientific target unavailable");
                const auto& evidence=science.policy->Definition().evidence;
                result.pushKV("target_numerator",evidence.target_numerator.convert_to<std::string>());
                result.pushKV("target_denominator",evidence.target_denominator.convert_to<std::string>());
            }
            if(!request.params[4].isNull()){
                const auto encoded=request.params[4].get_str();
                const auto report=uint256::FromHex(encoded);
                if(!report||report->IsNull()||report->GetHex()!=encoded)
                    throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected a canonical planned report root");
                const auto identity=lanes->ReportIdentity(*range,*report);
                const auto challenge=ScriptWorkChallenge({chain,identity,*hash},actor,budget.signature);
                if(!challenge)throw JSONRPCError(RPC_INVALID_PARAMETER,"Unsupported report signer");
                result.pushKV("report_id",identity.GetHex());
                result.pushKV("challenge",*challenge);
                if(!request.params[5].isNull()){
                    const auto input=request.params[5].get_str();
                    if(input.size()>4*((budget.signature.signature_bytes+2)/3))
                        throw JSONRPCError(RPC_INVALID_PARAMETER,"Report signature exceeds native bounds");
                    const auto signature=DecodeBase64(input);
                    if(!signature||EncodeBase64(*signature)!=input||
                       (lease ? !VerifyScriptWork({chain,identity,*hash},actor,*signature,budget.signature).proof
                              : !lanes->VerifyReport(tip,actor,round,*range,*report,*signature,budget.signature)))
                        throw JSONRPCError(RPC_VERIFY_ERROR,"Planned report signature rejected");
                    result.pushKV("signature_verified",true);
                    if(quoted_audit){
                        const auto text=request.params[11].get_str();
                        if(text.size()>2*(2*budget.signature.signature_bytes+82)||!IsHex(text))
                            throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected bounded signed genesis audit quotes");
                        const auto raw=ParseHex(text);
                        std::array<GenesisAuditNonce,2> quotes;
                        try {
                            DataStream input{std::as_bytes(std::span{raw})};
                            for(auto& quote:quotes) input>>quote;
                            if(!input.empty()||HexStr(raw)!=text)
                                throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected canonical genesis audit quotes");
                        } catch(const std::ios_base::failure&) {
                            throw JSONRPCError(RPC_INVALID_PARAMETER,"Malformed genesis audit quotes");
                        }
                        const TicketLaneReport signed_report{*range,round,actor,*report,*signature};
                        const auto seed=lanes->VerifyGenesisAuditNonces(tip,signed_report,quotes,budget.signature);
                        if(!seed)throw JSONRPCError(RPC_VERIFY_ERROR,"Genesis audit quote signatures rejected");
                        result.pushKV("audit_seed",seed->Seed().GetHex());
                        publish_partitions(NativeAuditPartitions(*report,seed->Seed()));
                    }
                }
            }else if(!request.params[5].isNull()){
                throw JSONRPCError(RPC_INVALID_PARAMETER,"A report signature requires its commitment");
            }
            if(!request.params[6].isNull()){
                const auto encoded=request.params[6].get_str();
                if(encoded.size()>2*CompactAuditOpeningMaxBytes||(!encoded.empty()&&!IsHex(encoded)))
                    throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected a bounded signed report batch");
                std::optional<VerifiedNativeRequestBlock> anchored;
                std::optional<Digest> batch_root;
                if(request.params[7].isNull()){
                    if(encoded.empty())throw JSONRPCError(RPC_INVALID_PARAMETER,"A pending batch requires its witness");
                }else{
                    const auto text=request.params[7].get_str();
                    const auto batch_hash=uint256::FromHex(text);
                    const auto* batch=batch_hash&&batch_hash->GetHex()==text
                        ?manager.m_blockman.LookupBlockIndex(*batch_hash):nullptr;
                    if(!batch||!batch->pprev||tip.GetAncestor(batch->nHeight)!=batch)
                        throw JSONRPCError(RPC_VERIFY_ERROR,"Report batch anchor is outside the verified branch");
                    auto block=history.archive.Load(view,tip,batch->nHeight,budget.schedule.archive).block;
                    if(!block)
                        throw JSONRPCError(RPC_VERIFY_ERROR,"Report batch anchor is unavailable");
                    batch_root=TicketReportBatchCoinbaseCommitment(*block->Coinbase(),chain);
                    if(!batch_root)throw JSONRPCError(RPC_VERIFY_ERROR,"Anchor has no canonical report batch commitment");
                    anchored=std::move(block);
                }
                const auto batch_bytes=encoded.empty()
                    ?history.archive.LoadCompactAuditOpenings(chain,*batch_root):std::optional{ParseHex(encoded)};
                if(!batch_bytes)throw JSONRPCError(RPC_VERIFY_ERROR,"Gold report batch witness unavailable");
                const auto batch=DecodeTicketReportBatch(*batch_bytes,CompactAuditOpeningMaxBytes);
                if(!batch||batch->plan!=lanes->Anchor()||(!encoded.empty()&&HexStr(*batch_bytes)!=encoded))
                    throw JSONRPCError(RPC_INVALID_PARAMETER,"Invalid canonical report batch witness");
                const auto& reports=batch->reports;
                if(!anchored){
                    if(!VerifiedTicketReportBatch::VerifyCandidate(tip,*lanes,reports,{},budget.signature))
                        throw JSONRPCError(RPC_VERIFY_ERROR,"Signed report batch rejected");
                    result.pushKV("batch_commitment",HexStr(TicketReportBatchRoot(reports,chain,tip.GetBlockHash(),batch->plan)));
                }else{
                    const auto verified=VerifiedTicketReportBatch::Verify(
                        view,tip,*anchored,*lanes,reports,{},budget.signature);
                    if(!verified)throw JSONRPCError(RPC_VERIFY_ERROR,"Signed batch does not match its Gold commitment");
                    result.pushKV("batch_anchor_verified",true);
                    if(const auto root=verified->ReportRoot(*range))
                        result.pushKV("committed_report_root",root->GetHex());
                    if(!encoded.empty()&&!history.archive.StoreCompactAuditOpenings(chain,*batch_root,*batch_bytes))
                        throw JSONRPCError(RPC_MISC_ERROR,"Could not retain the verified report batch");
                    if(const auto seed=verified->AuditChallenge(tip,*range)){
                        const auto report=verified->MakeAuditReport(view,tip,*policy.policy,*range);
                        if(!report)throw JSONRPCError(RPC_VERIFY_ERROR,"Anchored audit range does not match policy");
                        result.pushKV("audit_seed",seed->seed.GetHex());
                        publish_partitions(seed->partitions);
                        if(!request.params[8].isNull()){
                            const auto encoded=request.params[8].get_str();
                            if(encoded.size()>2*CompactAuditOpeningMaxBytes||!IsHex(encoded))
                                throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected a bounded planned audit witness");
                            const auto witness=ParseHex(encoded);
                            if(HexStr(witness)!=encoded)
                                throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected a canonical planned audit witness");
                            auto projected=ReadNativeAuditLedger(view,tip,history.archive,budget.policy,
                                                                 budget.schedule,budget.signature);
                            const auto id=lanes->RequestIdentity(*range);
                            if(!projected||!ApplyPlannedAuditWitness(*projected,view,tip,tip,*policy.policy,
                                history.archive,budget.schedule,budget.signature,witness,CompactAuditOpeningMaxBytes)||
                               !projected->contains(id)||!NativeAuditReportQualified(*projected,projected->at(id)))
                                throw JSONRPCError(RPC_VERIFY_ERROR,"Planned audit witness rejected");
                            result.pushKV("audit_verified_in_preview",true);
                        }
                    }
                }
                result.pushKV("batch_count",uint64_t{reports.size()});
            }else if(!request.params[7].isNull()){
                throw JSONRPCError(RPC_INVALID_PARAMETER,"A batch anchor requires its witness");
            }
            if(!request.params[8].isNull()&&!result.exists("audit_verified_in_preview"))
                throw JSONRPCError(RPC_INVALID_PARAMETER,"A planned audit requires the verified later seed");
            if(raw&&!wire.empty()&&!history.archive.StoreCompactAuditOpenings(chain,*commitment,*raw))
                throw JSONRPCError(RPC_MISC_ERROR,"Could not retain the canonical ticket plan");
            return result;
        }};
}
