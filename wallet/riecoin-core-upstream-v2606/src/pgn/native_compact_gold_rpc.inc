RPCMethod getpgngoldticketplan()
{
    return RPCMethod{
        "getpgngoldticketplan","Read the current ticket plan committed in the Gold chain.",
        {{"head_hash",RPCArg::Type::STR_HEX,RPCArg::Optional::NO,"Exact accepted chain tip"},
         {"challenge_anchor",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Exact accepted ancestor for a pending audit"},
         {"lease_successor",RPCArg::Type::BOOL,RPCArg::Optional::OMITTED,"Derive the next bounded lease output for the current tip"},
         {"common_work_window",RPCArg::Type::BOOL,RPCArg::Optional::OMITTED,"Resolve a page of the current V4 window in physical order"},
         {"common_after_range",RPCArg::Type::STR,RPCArg::Optional::OMITTED,"Exclusive physical range cursor for the same ready head"},
         {"self_ranges",RPCArg::Type::ARR,RPCArg::Optional::OMITTED,"Ranges to judge with the claim rule of a frontier chain, at most 1024",
             {{"range",RPCArg::Type::STR,RPCArg::Optional::OMITTED,"Zero-based physical range"}}}},
        RPCResult{RPCResult::Type::OBJ,"","Active Gold ticket plan",{
            {RPCResult::Type::STR_HEX,"head_hash","Accepted tip"},
            {RPCResult::Type::STR_HEX,"challenge_anchor",true,"Exact accepted ancestor selected for a pending audit"},
            {RPCResult::Type::STR_HEX,"anchor","Plan carrier"},
            {RPCResult::Type::NUM,"anchor_height","Height of the plan carrier"},
            {RPCResult::Type::NUM,"audit_centiles","Search centiles per compact audit slot"},
            {RPCResult::Type::BOOL,"audit_anchor_recovery","Canonical report anchor recovery is supported"},
            {RPCResult::Type::BOOL,"gold_followups","Audited Gold follow-up settlement is active"},
            {RPCResult::Type::ARR,"ticket_targets",true,"The target a ticket takes for all its gaps: the last row whose time is not after its start, newest first",{
                {RPCResult::Type::OBJ,"","An accepted block",{
                    {RPCResult::Type::NUM,"time","Its time"},
                    {RPCResult::Type::NUM,"merit_target_q16","Target of the block on top of it /65536"}}}}},
            {RPCResult::Type::BOOL,"open_early_audit_answers",true,"Verify an eligible answer from outside the historical plan"},
            {RPCResult::Type::STR_HEX,"plan","Canonical ticket plan"},
            {RPCResult::Type::OBJ,"lease_epoch",true,"Authenticated Work handover at the selected branch",{
                {RPCResult::Type::STR_HEX,"identity","Committed epoch descriptor identity"},
                {RPCResult::Type::STR_HEX,"checkpoint","Exact accepted checkpoint"},
                {RPCResult::Type::STR_HEX,"descriptor","Canonical epoch descriptor"},
                {RPCResult::Type::NUM,"plan_first_range_68",true,"Native plan floor when the epoch starts above it"}}},
            {RPCResult::Type::STR_HEX,"lease_successor",true,"Canonical candidate coinbase output for the next physical lease range"},
            {RPCResult::Type::ARR,"common_work_window",true,"Up to 100 native unretired ranges after the cursor, before filtering active signed grants",{
                {RPCResult::Type::OBJ,"","Available physical range",{
                    {RPCResult::Type::STR,"range","Zero-based physical range"},
                    {RPCResult::Type::NUM,"ordinal","Native plan ordinal"},
                    {RPCResult::Type::STR_HEX,"issuer","Native issuer script"}}}}}}},
        RPCExamples{""}, [](const RPCMethod&,const JSONRPCRequest& request)->UniValue {
            using namespace compact_gold_audit;
            auto& manager=EnsureAnyChainman(request.context);
            LOCK(cs_main);
            RequireNative(manager);
            const auto& chain=manager.GetConsensus().hashGenesisBlock;
            const auto& tip=Tip(manager);
            if (!NativeArchiveFreeGold(chain))
                throw JSONRPCError(RPC_MISC_ERROR,"The in-block Gold ticket plan is inactive");
            if (request.params[0].get_str()!=tip.GetBlockHash().GetHex())
                throw JSONRPCError(RPC_VERIFY_ERROR,"The accepted tip changed");
            const CBlockIndex* target=&tip;
            if (!request.params[1].isNull()) {
                const auto& value=request.params[1].get_str();
                const auto hash=uint256::FromHex(value);
                target=hash && hash->GetHex()==value ? manager.m_blockman.LookupBlockIndex(*hash) : nullptr;
                if (!target || tip.GetAncestor(target->nHeight)!=target)
                    throw JSONRPCError(RPC_VERIFY_ERROR,"Audit challenge is outside the accepted chain");
            }
            const bool wants_successor=!request.params[2].isNull() && request.params[2].get_bool();
            const bool wants_window=!request.params[3].isNull() && request.params[3].get_bool();
            std::optional<uint64_t> after_range;
            if (!request.params[4].isNull()) {
                const auto& text=request.params[4].get_str();
                after_range=text.size()<=20 ? ToIntegral<uint64_t>(text) : std::nullopt;
                if (!wants_window || !after_range || std::to_string(*after_range)!=text)
                    throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected the exact common Work page cursor");
            }
            if (wants_successor && target!=&tip)
                throw JSONRPCError(RPC_INVALID_PARAMETER,"Lease succession requires the current tip");
            if (wants_window && (target!=&tip || !manager.m_best_header ||
                manager.m_best_header->nHeight!=tip.nHeight || manager.IsInitialBlockDownload()))
                throw JSONRPCError(RPC_VERIFY_ERROR,"The common Work window requires the exact ready chain tip");
            const auto& view=manager.ActiveChainstate().CoinsTip();
            const auto height=GoldPlanHeightAt(view,tip,*target,chain);
            if (!height) throw JSONRPCError(RPC_VERIFY_ERROR,"Active Gold ticket plan is unavailable");
            const auto& budget=*manager.m_options.pgn_candidate_science_budget;
            const auto history=ReadOwnHistory(manager);
            const auto block=history.archive.Load(view,tip,*height,budget.schedule.archive).block;
            if (!block || !block->Coinbase()) throw JSONRPCError(RPC_VERIFY_ERROR,"Gold ticket plan carrier is unavailable");
            const auto plan=ReadEmbeddedTicketPlan(*block->Coinbase(),budget.signature,
                *height==0?GenesisPlanTag:SuccessorPlanTag);
            if (!plan) throw JSONRPCError(RPC_VERIFY_ERROR,"Gold ticket plan is invalid");
            DataStream encoded;
            encoded<<*plan;
            const auto* bytes=reinterpret_cast<const unsigned char*>(encoded.data());
            UniValue result{UniValue::VOBJ};
            result.pushKV("head_hash",tip.GetBlockHash().GetHex());
            if (!request.params[1].isNull()) result.pushKV("challenge_anchor",target->GetBlockHash().GetHex());
            result.pushKV("anchor",block->Block().GetHex());
            result.pushKV("anchor_height",*height);
            result.pushKV("audit_centiles",uint64_t(GoldAuditCentiles));
            result.pushKV("audit_anchor_recovery",true);
            result.pushKV("gold_followups",NativeGoldFollowupsActive(chain,tip,budget));
            if (OpenEarlyGoldAuditAnswers(chain,tip)) result.pushKV("open_early_audit_answers",true);
            if (TicketTargetActive(GoldChainRulesFor(chain),tip.GetMedianTimePast())) {
                const auto science=ReadChainSciencePolicy(view,tip,history.archive,budget.schedule.archive,budget.policy,
                    &budget.schedule,&budget.signature,ReplayCacheStorage::MemoryOnly);
                auto target=science.policy?NativeScientificHeaderTarget(*science.policy):std::nullopt;
                if (!target) throw JSONRPCError(RPC_MISC_ERROR,"Native Gold target is unavailable");
                UniValue targets{UniValue::VARR};
                const auto tell=[&](int64_t time,uint32_t merit) {
                    UniValue row{UniValue::VOBJ};
                    row.pushKV("time",time);
                    row.pushKV("merit_target_q16",uint64_t(merit));
                    targets.push_back(row);
                };
                // The newest first, the waits still to come after the tip included: a miner reads the target of any start here.
                auto until=std::numeric_limits<int64_t>::max();
                for (const auto* at=&tip;at;at=at->pprev) {
                    if (until-at->GetBlockTime()>TicketWaitFrom)
                        for (const auto& [waited,merit]:ReadWaitingTargets(view,*at,tip,history.archive,budget.schedule.archive,budget.policy)|std::views::reverse)
                            if (const auto time=at->GetBlockTime()+TicketWaitFrom+waited;time<until) tell(time,merit);
                    tell(at->GetBlockTime(),*target);
                    if (at->GetBlockTime()<=tip.GetBlockTime()-TicketStartReach || targets.size()>=1000) break;
                    until=at->GetBlockTime();
                    target=at->nBits;
                }
                result.pushKV("ticket_targets",targets);
            }
            result.pushKV("plan",HexStr(std::span{bytes,encoded.size()}));
            const auto ranges=ReadChainRangePolicy(view,tip,history.archive,budget.schedule.archive,budget.policy);
            if (!ranges.policy) throw JSONRPCError(RPC_MISC_ERROR,"Native range policy is unavailable");
            if (const auto rules=GoldChainRulesFor(chain); rules.SelfReservation()) {
                // Issuer-free chain: no lease epoch. The window is the chain's own bound;
                // nodes draw in its first 100 ranges minus the reservations they received.
                result.pushKV("ticket_rule","self_reservation");
                result.pushKV("self_window",uint64_t(rules.self_window));
                result.pushKV("self_reservation_identity",GoldSelfReservationIdentity(chain).GetHex());
                if (rules.self_reach) {
                    // Frontier rule: a claim is valid on any free range at most self_reach above the highest
                    // Gold. The list is what a node draws from: self_window free ranges, in order, from half
                    // a window below the highest Gold, so the free ranges above it are always in the list.
                    const auto frontier=GoldSelfFrontierAt(view,chain,tip);
                    if (!frontier) throw JSONRPCError(RPC_MISC_ERROR,"Gold self-reservation frontier is unavailable");
                    result.pushKV("self_reach",uint64_t(rules.self_reach));
                    result.pushKV("self_closed_count",frontier->closed);
                    if (frontier->top) result.pushKV("self_top",std::to_string(*frontier->top));
                    if (wants_window) {
                        // Where the drawing list starts (node-local, not a validity rule). Until 13 Dec 2026 it started
                        // half a window below the highest Gold and climbed with every higher Gold, so the free ranges
                        // left below were never drawn again: holes for ever and a drift to the end (Alex, tab 02 bar).
                        // As before 9 Dec, the list starts from the lowest range: a range closed by a Gold, or searched
                        // by a qualified settled report of the audit ledger at this tip, is skipped and not counted,
                        // so the list never fills with searched ranges (the reason of 67030b6). Without the ledger
                        // the former start is kept: drawing never stops (Astra, borne 11).
                        std::set<uint64_t> searched;
                        bool from_ledger{false};
                        if (const auto ledger=ReadRpcAuditLedger(manager,history,tip)) {
                            from_ledger=true;
                            for (const auto& entry:*ledger) {
                                if (!NativeAuditReportQualified(*ledger,entry.second)) continue;
                                if (const auto searched_range=GoldPhysicalRange(ranges.policy->Definition(),entry.second.range.start))
                                    searched.insert(*searched_range);
                            }
                        }
                        result.pushKV("self_draw_from",from_ledger?"lowest_unsearched":"frontier");
                        UniValue window{UniValue::VARR};
                        uint64_t free_ranges{0};
                        const uint64_t listed{from_ledger?GoldSelfDrawList:rules.self_window};
                        // Bounded: every step either adds one of the listed free ranges or passes a range that is
                        // closed (at most self_closed_count) or searched (at most the ledger size).
                        for (auto range=from_ledger?plan->first_range:GoldSelfDrawStart(plan->first_range,rules.self_window,*frontier);
                             free_ranges<listed && range<std::numeric_limits<uint64_t>::max(); ++range) {
                            // A moved search: nothing new is drawn on the ranges left behind, and it has an end.
                            if (rules.ticket_move_from) {
                                if (range>=rules.ticket_closed_first && range<rules.ticket_move_from) {
                                    range=rules.ticket_move_from-1;
                                    continue;
                                }
                                if (!TicketRangeOpen(rules,range,tip.nHeight+1)) break;
                            }
                            const bool closed=GoldRangeClosedOnBranch(view,chain,range);
                            if (closed || searched.count(range)) continue;
                            if (!GoldRangeInReach(plan->first_range,range,rules.self_reach,*frontier,closed)) break;
                            ++free_ranges;
                            if (!after_range || range>*after_range) window.push_back(std::to_string(range));
                        }
                        result.pushKV("self_reservation_window",std::move(window));
                    }
                    if (!request.params[5].isNull()) {
                        // The list above is where a node draws, not the rule: a free range below it stays
                        // claimable. A node asks here about the ranges of the live tickets it knows, with the
                        // function block validation uses, so a ticket is dropped only when a Gold closed its range.
                        const auto& asked=request.params[5].get_array();
                        if (asked.size()>1024) throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected at most 1024 ranges");
                        UniValue admitted{UniValue::VARR};
                        for (size_t index=0; index<asked.size(); ++index) {
                            const auto& text=asked[index].get_str();
                            const auto range=text.size()<=20 ? ToIntegral<uint64_t>(text) : std::nullopt;
                            if (!range || std::to_string(*range)!=text)
                                throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected exact range numbers");
                            if (GoldSelfWindowAdmits(view,chain,tip,plan->first_range,rules,*range)) admitted.push_back(text);
                        }
                        result.pushKV("self_admitted",std::move(admitted));
                    }
                    return result;
                }
                // C7: the count block validation uses for an O(1) window, when it applies at this tip.
                if (const auto closed=GoldSelfClosedCountAt(view,chain,tip)) result.pushKV("self_closed_count",*closed);
                if (wants_window) {
                    // The same set GoldRangeInSelfWindow accepts: the lowest free ranges, in order.
                    UniValue window{UniValue::VARR};
                    uint64_t free_ranges{0};
                    for (auto range=plan->first_range; free_ranges<rules.self_window &&
                         range<std::numeric_limits<uint64_t>::max(); ++range) {
                        if (GoldRangeClosedOnBranch(view,chain,range)) continue;
                        ++free_ranges;
                        if (!after_range || range>*after_range) window.push_back(std::to_string(range));
                    }
                    result.pushKV("self_reservation_window",std::move(window));
                }
                return result;
            }
            const auto leases=ReadGoldLeasePolicyAt(view,tip,*target,history.archive,*ranges.policy,
                budget.schedule.archive,budget.signature);
            if (!leases.available) throw JSONRPCError(RPC_VERIFY_ERROR,"Gold lease history is unavailable");
            if (wants_window && (!leases.Policy() || !leases.Policy()->epoch.end_range_68 ||
                leases.Policy()->epoch.width!=100))
                throw JSONRPCError(RPC_VERIFY_ERROR,"An accepted V4 Work window of 100 is required");
            if (const auto* lease = leases.Policy()) {
                GoldPlanCache plans;
                const auto* lease_plan = ReadGoldLeaseCarrierPlan(view,tip,*target,leases,history.archive,
                    *ranges.policy,budget.schedule.archive,budget.signature,plans);
                if (!lease_plan || lease->epoch.anchor != lease_plan->Anchor() ||
                    !lease->Authorizes(lease_plan->Actors()) || !GoldEpochFitsNativePlan(lease->epoch,*lease_plan))
                    throw JSONRPCError(RPC_VERIFY_ERROR,"Gold handover plan or authority is invalid");
                UniValue epoch{UniValue::VOBJ};
                epoch.pushKV("identity",lease->epoch.identity.GetHex());
                epoch.pushKV("checkpoint",lease->epoch.checkpoint.GetHex());
                epoch.pushKV("descriptor",HexStr(leases.handover->descriptor));
                const auto floor = lease_plan->FirstOrdinaryRange();
                if (lease->epoch.end_range_68 && lease->epoch.first_range_68 != std::optional{floor})
                    epoch.pushKV("plan_first_range_68",floor);
                result.pushKV("lease_epoch",std::move(epoch));
                if (wants_window) {
                    if (lease_plan->Anchor()!=block->Block())
                        throw JSONRPCError(RPC_VERIFY_ERROR,"The V4 Work window belongs to a different plan");
                    const auto verified_fact = [&](const std::optional<FactClaim>& fact) {
                        if (!fact) return false;
                        const auto* carrier=manager.m_blockman.LookupBlockIndex(fact->block);
                        if (!carrier || tip.GetAncestor(carrier->nHeight)!=carrier ||
                            !carrier->IsValid(BLOCK_VALID_SCRIPTS))
                            throw JSONRPCError(RPC_VERIFY_ERROR,"The physical Work fact is outside the verified branch");
                        return true;
                    };
                    const auto slots=GoldCommonWorkWindow(lease->epoch,*lease_plan,[&](uint64_t range) {
                        if (verified_fact(view.GetPgnFact(GoldPhysicalClaimKey(chain,range)))) return true;
                        const auto fact=view.GetPgnFact(EarlyGoldAuditRangeKey(chain,range));
                        if (!verified_fact(fact)) return false;
                        if (view.GetPgnFact(EarlyGoldAuditRequestKey(chain,lease_plan->RequestIdentity(range)))!=fact)
                            throw JSONRPCError(RPC_VERIFY_ERROR,"The physical audit differs from the native Work request");
                        return true;
                    },after_range);
                    UniValue common{UniValue::VARR};
                    for (const auto& slot : slots) {
                        UniValue row{UniValue::VOBJ};
                        row.pushKV("range",std::to_string(slot.range));
                        row.pushKV("ordinal",slot.ordinal);
                        row.pushKV("issuer",HexStr(slot.issuer));
                        common.push_back(std::move(row));
                    }
                    result.pushKV("common_work_window",std::move(common));
                }
                if (wants_successor && lease->epoch.end_range_68 && lease_plan->Anchor()==block->Block()) {
                    const auto authorities=ReadGoldLeaseAuthorities(view,tip,history.archive,budget.policy,
                        budget.schedule,budget.signature);
                    if (!authorities) throw JSONRPCError(RPC_MISC_ERROR,"Native Work authority history is unavailable");
                    const auto next=DeriveGoldLeaseSuccessor(*leases.handover,tip.GetBlockHash(),*lease_plan,
                        *authorities,MAX_BLOCK_WEIGHT / WITNESS_SCALE_FACTOR,budget.signature);
                    if (next) result.pushKV("lease_successor",HexStr(BuildGoldLeaseSuccessorScript(*next)));
                }
            }
            return result;
        }
    };
}

RPCMethod getpgngoldreportanchor()
{
    return RPCMethod{
        "getpgngoldreportanchor","Recover an active signed report from its canonical Gold commitment.",
        {{"head_hash",RPCArg::Type::STR_HEX,RPCArg::Optional::NO,"Exact accepted chain tip"},
         {"report_height",RPCArg::Type::NUM,RPCArg::Optional::NO,"Original report commitment height"},
         {"report_block",RPCArg::Type::STR_HEX,RPCArg::Optional::NO,"Original report commitment block"},
         {"claim",RPCArg::Type::STR_HEX,RPCArg::Optional::NO,"Signed report and Merkle path"}},
        RPCResult{RPCResult::Type::OBJ_DYN,"","Canonical audit anchor or null inclusion",{
            {RPCResult::Type::ELISION,"","Exact branch scope and verified report"}}},
        RPCExamples{""}, [](const RPCMethod&,const JSONRPCRequest& request)->UniValue {
            using namespace compact_gold_audit;
            auto& manager=EnsureAnyChainman(request.context);
            LOCK(cs_main);
            RequireNative(manager);
            const auto& chain=manager.GetConsensus().hashGenesisBlock;
            const auto& tip=Tip(manager);
            if (!NativeArchiveFreeGold(chain))
                throw JSONRPCError(RPC_MISC_ERROR,"The in-block Gold report verifier is inactive");
            if (request.params[0].get_str()!=tip.GetBlockHash().GetHex())
                throw JSONRPCError(RPC_VERIFY_ERROR,"The accepted tip changed");

            const auto height=request.params[1].getInt<int32_t>();
            const auto supplied=request.params[2].get_str();
            const auto block_hash=uint256::FromHex(supplied);
            const auto& budget=*manager.m_options.pgn_candidate_science_budget;
            const size_t max_bytes=std::min<size_t>(budget.maximum_script_bytes,
                budget.signature.signature_bytes+budget.signature.script_bytes+1024);
            const auto script=ReadNativeGoldScript(request.params[3],max_bytes);
            if (height<=0 || !block_hash || block_hash->IsNull() || block_hash->GetHex()!=supplied || !script)
                throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected a bounded Gold report anchor");
            CMutableTransaction container;
            container.vout.emplace_back(0,*script);
            const auto claim=ReadGoldClaim(CTransaction{container},WireBudget{max_bytes,1,budget.signature});
            if (!claim) throw JSONRPCError(RPC_INVALID_PARAMETER,"Invalid signed Gold report");

            UniValue result{UniValue::VOBJ};
            result.pushKV("head_hash",tip.GetBlockHash().GetHex());
            result.pushKV("genesis",chain.GetHex());
            result.pushKV("request_id",claim->request.GetHex());
            auto absent=[&]() {
                result.pushKV("inclusion",UniValue{});
                return result;
            };
            // Only an already seeded report is eligible to resume audit work.
            const auto* carrier=height<tip.nHeight ? tip.GetAncestor(height) : nullptr;
            if (!carrier || carrier->GetBlockHash()!=*block_hash) return absent();

            const auto& view=manager.ActiveChainstate().CoinsTip();
            const auto history=ReadOwnHistory(manager);
            ReceiptEntry anchor_location;
            anchor_location.report_height=height;
            anchor_location.seed_height=height+1;
            const auto anchors=ReadBranchAnchors(view,tip,tip,history.archive,budget.schedule.archive,anchor_location);
            if (!anchors || !VerifyReportCommitment(claim->proof,{ToHash(chain),ToHash(claim->request)},
                    anchors->report_root,anchors->report_parent,claim->owner,budget.signature,
                    ReportAuditsActive(GoldChainRulesFor(chain),height))) return absent();

            const auto policy=ReadChainRangePolicy(view,tip,history.archive,budget.schedule.archive,budget.policy);
            if (!policy.policy) throw JSONRPCError(RPC_MISC_ERROR,"Native range policy is unavailable");
            GoldPlanCache plans;
            const auto reference=claim->lease ? claim->lease->epoch : std::nullopt;
            const auto leases=reference
                ? ReadGoldLeasePolicyByIdentityAt(view,tip,*carrier->pprev,reference->identity,history.archive,*policy.policy,
                    budget.schedule.archive,budget.signature)
                : ReadGoldLeasePolicyAt(view,tip,*carrier->pprev,history.archive,*policy.policy,
                    budget.schedule.archive,budget.signature);
            const auto* lane=reference
                ? ReadGoldLeaseCarrierPlan(view,tip,*carrier->pprev,leases,history.archive,*policy.policy,
                    budget.schedule.archive,budget.signature,plans)
                : ReadGoldPlanForRequest(view,tip,*carrier->pprev,history.archive,budget.schedule.archive,
                    *policy.policy,budget.signature,claim->range,claim->request,plans);
            if (!lane || !leases.available || height>lane->LastReportHeight() ||
                !VerifyAssignedGoldClaim(*claim,*lane,leases.Policy(),budget.signature)) return absent();

            UniValue inclusion{UniValue::VOBJ},path{UniValue::VARR},seed{UniValue::VOBJ};
            for (const auto& sibling : claim->proof.report_path) path.push_back(HexStr(sibling));
            seed.pushKV("block",anchors->seed_block.GetHex());
            seed.pushKV("material",anchors->seed_material.GetHex());
            inclusion.pushKV("commitment",HexStr(anchors->report_root));
            inclusion.pushKV("block",anchors->report_block.GetHex());
            inclusion.pushKV("height",height);
            inclusion.pushKV("parent",anchors->report_parent.GetHex());
            inclusion.pushKV("position",uint64_t(claim->proof.report_index));
            inclusion.pushKV("path",std::move(path));
            inclusion.pushKV("signature",EncodeBase64(claim->proof.owner_signature));
            inclusion.pushKV("count_root",HexStr(claim->proof.count_root));
            inclusion.pushKV("scientific_root",HexStr(claim->proof.scientific_root));
            inclusion.pushKV("owner",HexStr(claim->owner));
            inclusion.pushKV("range",std::to_string(claim->range));
            inclusion.pushKV("round",uint64_t(claim->round));
            inclusion.pushKV("anchor",lane->Anchor().GetHex());
            inclusion.pushKV("seed",std::move(seed));
            inclusion.pushKV("audit_centiles",uint64_t(GoldAuditCentiles));
            result.pushKV("inclusion",std::move(inclusion));
            return result;
        }
    };
}

RPCMethod getpgncompactreceipts()
{
    return RPCMethod{
        "getpgncompactreceipts","Validate active audit receipts or recover them from an orphan Gold block.",
        {{"head_hash",RPCArg::Type::STR_HEX,RPCArg::Optional::NO,"Exact accepted chain tip"},
         {"source_type",RPCArg::Type::STR,RPCArg::Optional::NO,"script or block"},
         {"source",RPCArg::Type::STR_HEX,RPCArg::Optional::NO,"Receipt script or validated orphan Gold hash"}},
        RPCResult{RPCResult::Type::OBJ_DYN,"","Validated receipt entries",{
            {RPCResult::Type::ELISION,"","Report identity and canonical entry bytes"}}},
        RPCExamples{""}, [](const RPCMethod&,const JSONRPCRequest& request)->UniValue {
            using namespace compact_gold_audit;
            auto& manager=EnsureAnyChainman(request.context);
            LOCK(cs_main);
            RequireNative(manager);
            const auto& chain=manager.GetConsensus().hashGenesisBlock;
            const auto& tip=Tip(manager);
            if (!NativeArchiveFreeGold(chain))
                throw JSONRPCError(RPC_MISC_ERROR,"The in-block Gold audit verifier is inactive");
            if (request.params[0].get_str()!=tip.GetBlockHash().GetHex())
                throw JSONRPCError(RPC_VERIFY_ERROR,"The accepted tip changed");
            const auto& budget=*manager.m_options.pgn_candidate_science_budget;
            const size_t max_bytes=MAX_BLOCK_WEIGHT/WITNESS_SCALE_FACTOR;
            const WireBudget wire{max_bytes,max_bytes/96,budget.signature};
            CTransactionRef coinbase;
            const auto kind=request.params[1].get_str();
            if (kind=="script") {
                const auto script=ReadNativeGoldScript(request.params[2],budget.maximum_script_bytes);
                if (!script) throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected a compact Gold audit script");
                CMutableTransaction tx;
                tx.vout.emplace_back(0,*script);
                coinbase=MakeTransactionRef(tx);
            } else if (kind=="block") {
                const auto& encoded=request.params[2].get_str();
                const auto hash=uint256::FromHex(encoded);
                const auto* old=hash&&hash->GetHex()==encoded?manager.m_blockman.LookupBlockIndex(*hash):nullptr;
                if (!old || old->nHeight<=0 || !old->IsValid(BLOCK_VALID_SCRIPTS) ||
                    !(old->nStatus&BLOCK_HAVE_DATA) || tip.GetAncestor(old->nHeight)==old)
                    throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected a validated orphan Gold block");
                CBlock block;
                if (!manager.m_blockman.ReadBlock(block,*old) || block.vtx.empty() || !block.vtx.front()->IsCoinBase())
                    throw JSONRPCError(RPC_MISC_ERROR,"Orphan Gold block bytes unavailable");
                coinbase=block.vtx.front();
            } else {
                throw JSONRPCError(RPC_INVALID_PARAMETER,"Choose script or block receipt source");
            }
            UniValue result{UniValue::VOBJ},accepted{UniValue::VARR};
            result.pushKV("head_hash",tip.GetBlockHash().GetHex());
            result.pushKV("genesis",chain.GetHex());
            if (!HasReceiptScript(*coinbase)) {
                if (kind=="script") throw JSONRPCError(RPC_INVALID_PARAMETER,"Missing compact Gold receipt");
                result.pushKV("entries",std::move(accepted));
                return result;
            }
            const auto entries=ReadReceiptScript(*coinbase,wire);
            if (!entries) throw JSONRPCError(RPC_INVALID_PARAMETER,"Malformed compact Gold receipt");
            const auto& view=manager.ActiveChainstate().CoinsTip();
            const auto history=ReadOwnHistory(manager);
            const auto policy=ReadChainRangePolicy(view,tip,history.archive,budget.schedule.archive,budget.policy);
            if (!policy.policy) throw JSONRPCError(RPC_MISC_ERROR,"Native range policy is unavailable");
            const auto ledger=ReadNativeAuditLedger(view,tip,history.archive,budget.policy,budget.schedule,budget.signature);
            if (!ledger) throw JSONRPCError(RPC_MISC_ERROR,"Native Gold proof state is unavailable");
            GoldPlanCache plans;
            for (const auto& entry:*entries) {
                const auto* assignment = entry.report_height > 0 ? tip.GetAncestor(entry.report_height-1) : nullptr;
                const auto* lane = assignment ? ReadGoldPlanForRequest(view,tip,*assignment,history.archive,
                    budget.schedule.archive,*policy.policy,budget.signature,entry.range,entry.request,plans) : nullptr;
                if (!lane || !VerifyLaneReceipt(view,tip,tip,history.archive,budget.schedule.archive,budget.signature,*policy.policy,
                                       *lane,*ledger,entry)) {
                    if (kind=="block") continue;
                    throw JSONRPCError(RPC_VERIFY_ERROR,"Gold audit receipt is stale, invalid or already settled");
                }
                DataStream stream;
                wire_detail::WriteEntry(stream,entry);
                const auto* bytes=reinterpret_cast<const unsigned char*>(stream.data());
                UniValue row{UniValue::VOBJ};
                row.pushKV("request_id",entry.request.GetHex());
                row.pushKV("entry",HexStr(std::span{bytes,stream.size()}));
                accepted.push_back(std::move(row));
            }
            result.pushKV("entries",std::move(accepted));
            return result;
        }
    };
}
