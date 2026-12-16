RPCMethod pgnpreviewearlyaudit()
{
    return RPCMethod{
        "pgnpreviewearlyaudit","Qualify a pre-Gold audit challenge on the active chain.",
        {{"head_hash",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Accepted block when the challenge was issued"},
         {"report",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Report and owner acknowledgement"},
         {"challenger",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Enrolled challenge signer"},
         {"nonce",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Opening of the signed challenge pledge"},
         {"pledge",RPCArg::Type::STR,RPCArg::Optional::OMITTED,"Challenger's BIP322 signature on the pledge"},
         {"counts_opening",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Canonical Merkle opening for the computed sample"},
         {"answers",RPCArg::Type::ARR,RPCArg::Optional::OMITTED,"Both signed sample answers, in slot order",{
             {"answer",RPCArg::Type::OBJ,RPCArg::Optional::OMITTED,"Signed sample answer",{
                 {"actor",RPCArg::Type::STR_HEX,RPCArg::Optional::NO,"Audit signer"},
                 {"signature",RPCArg::Type::STR,RPCArg::Optional::NO,"BIP322 signature on this slot"}}}}},
         {"wire_receipt",RPCArg::Type::STR_HEX,RPCArg::Optional::OMITTED,"Canonical receipt bytes, sufficient on their own"},
         {"require_independent_authority",RPCArg::Type::BOOL,RPCArg::Optional::OMITTED,"Require authenticated operator identities at the challenge anchor"}},
        RPCResult{RPCResult::Type::OBJ_DYN,"","Verified preview scope",{
            {RPCResult::Type::ELISION,"","Bound challenge, sample and identity assurance"}}},
        RPCExamples{""}, [](const RPCMethod&,const JSONRPCRequest& request)->UniValue {
            using namespace compact_gold_audit;
            auto& manager=EnsureAnyChainman(request.context);
            LOCK(cs_main);
            RequireNative(manager);
            const auto& chain=manager.GetConsensus().hashGenesisBlock;
            const auto& tip=Tip(manager);
            if (!NativeArchiveFreeGold(chain))
                throw JSONRPCError(RPC_MISC_ERROR,"Early Gold audit qualification is unavailable");
            const auto& budget=*manager.m_options.pgn_candidate_science_budget;
            UniValue normalized{UniValue::VARR};
            if (request.params[0].isNull() && !request.params[7].isNull()) {
                for (size_t field = 1; field < 7; ++field) {
                    if (!request.params[field].isNull()) {
                        throw JSONRPCError(RPC_INVALID_PARAMETER,"Supply either the entire receipt or its fields");
                    }
                }
                const WireBudget limits{budget.maximum_script_bytes,1,budget.signature};
                const auto wire = ReadNativeGoldScript(request.params[7],limits.payload_bytes);
                const auto compact = wire ? kzg_preview::DecodeCompactEarlyReceipt(*wire,limits) : std::nullopt;
                if (wire && kzg_preview::IsAutonomousReceipt(*wire)) {
                    if (!compact || !compact->autonomous)
                        throw JSONRPCError(RPC_INVALID_PARAMETER,"Malformed autonomous audit receipt");
                    if (request.params[8].isTrue())
                        throw JSONRPCError(RPC_VERIFY_ERROR,"Independent early audit authority is unverified at the challenge anchor");
                    const auto& terms = compact->terms;
                    if (!BranchIndex(tip, manager.m_blockman.LookupBlockIndex(terms.challenge_anchor)))
                        throw JSONRPCError(RPC_VERIFY_ERROR,"The early audit anchor is outside the accepted chain");
                    const auto& view = manager.ActiveChainstate().CoinsTip();
                    const auto history = ReadOwnHistory(manager);
                    const auto ranges = ReadChainRangePolicy(view, tip, history.archive, budget.schedule.archive, budget.policy);
                    if (!ranges.policy) throw JSONRPCError(RPC_MISC_ERROR,"Native range policy is unavailable");
                    GoldPlanCache plans;
                    const auto checked = kzg_preview::ReadPrivateGoldFixtureWitness(
                        *wire, tip, manager, view, history.archive, *ranges.policy, plans);
                    if (!checked) throw JSONRPCError(RPC_VERIFY_ERROR,"Invalid autonomous audit receipt on this branch");
                    const auto& report = terms.report;
                    const auto identity = ReportIdentity({ToHash(chain), ToHash(report.request)},
                                                         report.proof.count_root, report.proof.scientific_root);
                    UniValue result{UniValue::VOBJ}, slots{UniValue::VARR};
                    for (const auto& slot : checked->proof.indices) {
                        UniValue centiles{UniValue::VARR};
                        for (auto index : slot) centiles.push_back(uint64_t(index));
                        slots.push_back(std::move(centiles));
                    }
                    result.pushKV("head_hash",tip.GetBlockHash().GetHex());
                    result.pushKV("challenge_anchor",terms.challenge_anchor.GetHex());
                    result.pushKV("request_id",report.request.GetHex());
                    result.pushKV("report_id",uint256{identity}.GetHex());
                    result.pushKV("audit_seed",checked->proof.seed.GetHex());
                    result.pushKV("centiles",std::move(slots));
                    result.pushKV("registered_operators",false);
                    result.pushKV("autonomous_opening_verified",true);
                    result.pushKV("answers_verified",true);
                    result.pushKV("receipt_hex",HexStr(*wire));
                    result.pushKV("witness_reservation",GoldAuditWitnessReservation(Bytes{wire->begin(),wire->end()}).GetHex());
                    return result;
                }
                const auto receipt = compact ? std::optional{compact->terms}
                    : wire ? DecodeEarlyAuditReceipt(*wire,limits) : std::nullopt;
                if (!receipt) throw JSONRPCError(RPC_INVALID_PARAMETER,"Malformed early audit receipt");
                const auto claim = BuildGoldClaimScript(receipt->report,limits);
                if (!claim) throw JSONRPCError(RPC_INVALID_PARAMETER,"Malformed early audit report");
                normalized.push_back(receipt->challenge_anchor.GetHex());
                normalized.push_back(HexStr(*claim));
                normalized.push_back(HexStr(receipt->challenger));
                normalized.push_back(receipt->nonce.GetHex());
                normalized.push_back(EncodeBase64(receipt->pledge));
                std::string opening_hex;
                opening_hex.reserve(receipt->opening.size()*64);
                for (const auto& node : receipt->opening) opening_hex += HexStr(node);
                normalized.push_back(compact ? HexStr(compact->sampled_counts) : opening_hex);
                UniValue answers{UniValue::VARR};
                for (size_t slot = 0; slot < SlotCount; ++slot) {
                    UniValue answer{UniValue::VOBJ};
                    answer.pushKV("actor",HexStr(receipt->auditors[slot]));
                    answer.pushKV("signature",EncodeBase64(receipt->answers[slot]));
                    answers.push_back(std::move(answer));
                }
                normalized.push_back(std::move(answers));
                normalized.push_back(request.params[7]);
            }
            const auto& params = normalized.size() ? normalized : request.params;
            const auto anchor_text=params[0].get_str();
            const auto anchor_hash=uint256::FromHex(anchor_text);
            const auto* anchor=anchor_hash && anchor_hash->GetHex()==anchor_text
                ? manager.m_blockman.LookupBlockIndex(*anchor_hash) : nullptr;
            if (!anchor || tip.GetAncestor(anchor->nHeight)!=anchor)
                throw JSONRPCError(RPC_VERIFY_ERROR,"The early audit anchor is outside the accepted chain");
            if (AutonomousAuditsActive(GoldChainRulesFor(chain),
                    ClaimAnchorActive(GoldChainRulesFor(chain), anchor->nHeight) ? anchor->nHeight : anchor->nHeight - 1))
                throw JSONRPCError(RPC_VERIFY_ERROR,"This report requires a complete autonomous audit receipt");

            const size_t max_bytes=std::min<size_t>(budget.maximum_script_bytes,
                budget.signature.signature_bytes+budget.signature.script_bytes+1024);
            const auto script=ReadNativeGoldScript(params[1],max_bytes);
            const auto challenger=ReadNativeGoldScript(params[2],budget.signature.script_bytes);
            const auto nonce_text=params[3].get_str();
            const auto nonce=uint256::FromHex(nonce_text);
            const auto pledge_text=params[4].get_str();
            if (!script || !challenger || !nonce || nonce->GetHex()!=nonce_text ||
                pledge_text.size()>4*((budget.signature.signature_bytes+2)/3))
                throw JSONRPCError(RPC_INVALID_PARAMETER,"Invalid early audit opening scope");
            const auto pledge=DecodeBase64(pledge_text);
            if (!pledge || pledge->empty() || EncodeBase64(*pledge)!=pledge_text)
                throw JSONRPCError(RPC_INVALID_PARAMETER,"Invalid Gold challenge pledge signature");
            CMutableTransaction envelope;
            envelope.vout.emplace_back(0,*script);
            const auto report=ReadGoldClaim(CTransaction{envelope},WireBudget{max_bytes,1,budget.signature});
            // A place in a batch is only for a report that is not its block's Gold, on a chain that
            // audits every report (ReadOpenReportAudit below checks the place itself).
            const bool batch_member=report && (report->proof.report_index!=0 || !report->proof.report_path.empty());
            if (!report || (batch_member && !OpenGoldAudits(pgn::core::GoldChainRulesFor(chain))))
                throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected an early report acknowledgement");

            const auto& view=manager.ActiveChainstate().CoinsTip();
            const auto history=ReadOwnHistory(manager);
            const auto policy=ReadChainRangePolicy(view,tip,history.archive,budget.schedule.archive,budget.policy);
            if (!policy.policy) throw JSONRPCError(RPC_MISC_ERROR,"Native range policy is unavailable");
            GoldPlanCache plans;
            // Issuer-free chains: no lease policy and no enrolled roles. The anchor is the
            // beacon after the claim block, the samples come from it, and the two answers
            // come from drawn authors, exactly as block validation checks them
            // (OpenEarlyAuditMatchesChain).
            const auto rules=pgn::core::GoldChainRulesFor(chain);
            const bool open_audit=OpenGoldAudits(rules);
            // A self reservation carries its window anchor where an epoch lease carries its epoch: not an epoch.
            const auto reference=report->lease && !rules.SelfReservation() ? report->lease->epoch : std::nullopt;
            const auto read_lease_policy = [&](const CBlockIndex& target) {
                if (rules.SelfReservation()) return GoldLeasePolicyState{true,{}};
                return reference
                    ? ReadGoldLeasePolicyByIdentityAt(view,tip,target,reference->identity,history.archive,*policy.policy,
                        budget.schedule.archive,budget.signature)
                    : ReadGoldLeasePolicyAt(view,tip,target,history.archive,*policy.policy,
                        budget.schedule.archive,budget.signature);
            };
            const auto active=read_lease_policy(tip);
            const auto challenged=read_lease_policy(*anchor);
            const auto* lane=reference
                ? ReadGoldLeaseCarrierPlan(view,tip,*anchor,challenged,history.archive,*policy.policy,
                    budget.schedule.archive,budget.signature,plans)
                : ReadGoldPlanForRequest(view,tip,*anchor,history.archive,budget.schedule.archive,
                    *policy.policy,budget.signature,report->range,report->request,plans);
            if (open_audit) {
                // The same checks as below, named one by one: an issuer-free node has nobody to ask why.
                if (!lane) throw JSONRPCError(RPC_VERIFY_ERROR,"The Gold plan of this request is unavailable at the beacon");
                if (tip.nHeight>=lane->LastReportHeight())
                    throw JSONRPCError(RPC_VERIFY_ERROR,"The Gold plan of this request takes no more reports");
                if (!VerifyAssignedGoldClaim(*report,*lane,active.Policy(),budget.signature))
                    throw JSONRPCError(RPC_VERIFY_ERROR,"The report is not its owner's reservation on this plan");
            }
            if (!lane || !active.available || !challenged.available || tip.nHeight>=lane->LastReportHeight() ||
                !VerifyAssignedGoldClaim(*report,*lane,active.Policy(),budget.signature) ||
                (!open_audit && !GoldClaimChallenger(*report,*lane,challenged.Policy(),*challenger)))
                throw JSONRPCError(RPC_VERIFY_ERROR,"Early audit roles differ from the current Gold plan");

            std::optional<OpenGoldAudit> open;
            bool registered=false;
            if (open_audit) {
                // Any script but the miner's may open: the challenger no longer chooses the samples.
                open=ReadOpenReportAudit(view,tip,*anchor,history.archive,chain,budget.schedule.archive,
                                         budget.signature,*report);
                if (!open || *challenger==report->owner)
                    throw JSONRPCError(RPC_VERIFY_ERROR,batch_member
                        ? "The early audit anchor is not the beacon of this report's block"
                        : "The early audit anchor is not the beacon of this Gold claim");
                if (batch_member && !TicketAuditAdmitted(view,*open->claimed_at,history.archive,chain,rules,
                                                         lane->FirstOrdinaryRange(),*report))
                    throw JSONRPCError(RPC_VERIFY_ERROR,
                        "This ticket's range was not open when its block was mined, or its report was audited as a Gold");
                // The receipt enters the block after the tip.
                if (batch_member && pgn::core::UniqueTicketsActive(rules,tip.nHeight+1) &&
                    TicketRangeTaken(view,chain,report->range))
                    throw JSONRPCError(RPC_VERIFY_ERROR,"This ticket was already settled by another report");
            } else {
            const auto ledger=ReadRpcAuditLedger(manager,history,tip);
            if (!ledger) throw JSONRPCError(RPC_MISC_ERROR,"Native audit roles are unavailable");
            if (NativeAuditOperator(*ledger,report->owner)==NativeAuditOperator(*ledger,*challenger))
                throw JSONRPCError(RPC_VERIFY_ERROR,"Early audit qualification requires separate roles");
            const auto owner_role=ledger->participants.find(Bytes{report->owner.begin(),report->owner.end()});
            const auto challenger_role=ledger->participants.find(Bytes{challenger->begin(),challenger->end()});
            // Registration at the current tip is evidence only for challenges
            // anchored there. A later registration must never qualify an older
            // challenge. The compact proof itself does not establish this role.
            registered=anchor==&tip && owner_role!=ledger->participants.end() &&
                challenger_role!=ledger->participants.end() && challenger_role->second.may_audit &&
                !owner_role->second.operator_id.IsNull() && !challenger_role->second.operator_id.IsNull() &&
                owner_role->second.operator_id!=challenger_role->second.operator_id;
            }
            if (request.params[8].isTrue() && !registered) {
                throw JSONRPCError(RPC_VERIFY_ERROR,"Independent early audit authority is unverified at the challenge anchor");
            }

            const EarlyAuditScope scope{chain,anchor->GetBlockHash(),report->request,report->owner,*challenger};
            const auto identity=ReportIdentity({ToHash(chain),ToHash(report->request)},report->proof.count_root,
                                               report->proof.scientific_root);
            const auto quoted=VerifyEarlyAuditQuote(scope,*nonce,uint256{identity},*pledge,
                                                 report->proof.owner_signature,budget.signature);
            if (!quoted) throw JSONRPCError(RPC_VERIFY_ERROR,"Early audit signatures do not bind this report and opening");
            const auto seed=std::optional{GoldAuditSampleSeed(rules,*quoted,chain,anchor->GetBlockHash(),
                                                              report->request,uint256{identity})};
            const auto samples=NativeAuditPartitions<GoldAuditCentiles>(uint256{report->proof.count_root},*seed);
            UniValue result{UniValue::VOBJ},slots{UniValue::VARR};
            if (params[5].isNull() && !params[6].isNull()) {
                throw JSONRPCError(RPC_INVALID_PARAMETER,"Signed early audit answers require a count opening");
            }
            if (!params[7].isNull() && params[6].isNull()) {
                throw JSONRPCError(RPC_INVALID_PARAMETER,"An early audit receipt requires signed answers");
            }
            if (!params[5].isNull()) {
                constexpr auto node_bytes = compact_gold_audit::Hash{}.size();
                const auto wire = ReadNativeGoldScript(params[5], TreeWidth * node_bytes);
                const bool kzg = wire && wire->size()==161 && (*wire)[0]==0x4b;
                if (!wire || wire->empty() || (!kzg && wire->size() % node_bytes != 0)) {
                    throw JSONRPCError(RPC_INVALID_PARAMETER,"Invalid early audit count opening");
                }
                Frontier opening;
                for (size_t offset = 0; !kzg && offset < wire->size(); offset += node_bytes) {
                    compact_gold_audit::Hash node;
                    std::copy_n(wire->begin() + offset, node.size(), node.begin());
                    opening.push_back(node);
                }
                Partitions indices{};
                for (size_t slot = 0; slot < indices.size(); ++slot) {
                    std::ranges::copy(samples[slot], indices[slot].begin());
                }
                const auto leaves = kzg ? kzg_preview::VerifyCompactCountOpenings(*wire,
                    {ToHash(chain),ToHash(report->request)},indices,report->proof.count_root)
                    : VerifyOpening(report->proof.count_root, indices, opening);
                if (!leaves) {
                    throw JSONRPCError(RPC_VERIFY_ERROR,"Early audit count opening does not match its report root");
                }
                result.pushKV("counts_opening_verified", true);
                if (!params[6].isNull()) {
                    const auto& answers = params[6].get_array();
                    if (answers.size() != SlotCount) {
                        throw JSONRPCError(RPC_INVALID_PARAMETER,"Expected two early audit answers");
                    }
                    const SignedAuditScope answer_scope{{ToHash(chain),ToHash(report->request)},
                        ToHash(anchor->GetBlockHash()),ToHash(*seed),report->proof.count_root,report->proof.scientific_root};
                    std::array<CScript,SlotCount> actors;
                    std::array<Bytes,SlotCount> signatures;
                    const bool open_answers=OpenEarlyGoldAuditAnswers(chain,tip);
                    for (size_t slot = 0; slot < answers.size(); ++slot) {
                        const auto& answer = answers[slot].get_obj();
                        const auto actor = ReadNativeGoldScript(answer["actor"],budget.signature.script_bytes);
                        const auto encoded = answer["signature"].get_str();
                        if (!actor || (!open_audit && !EarlyGoldAnswerAllowed(*lane,*report,*actor,open_answers)) ||
                            encoded.size() > 4*((budget.signature.signature_bytes+2)/3)) {
                            throw JSONRPCError(RPC_INVALID_PARAMETER,"Early audit answer uses an invalid signer or signature");
                        }
                        auto signature = DecodeBase64(encoded);
                        if (!signature || signature->empty() || EncodeBase64(*signature) != encoded) {
                            throw JSONRPCError(RPC_INVALID_PARAMETER,"Early audit signature encoding is invalid");
                        }
                        actors[slot] = *actor;
                        signatures[slot] = std::move(*signature);
                    }
                    // The receipt enters the block after the tip: its parent is the tip.
                    if (open && !GoldOpenAuditorsAllowed(open->draw,actors,*challenger,report->owner,
                                                         uint32_t(tip.nHeight-anchor->nHeight))) {
                        throw JSONRPCError(RPC_VERIFY_ERROR,"Early audit answers are not from two drawn authors");
                    }
                    if (!VerifyEarlySampleAnswers(answer_scope,indices,*leaves,actors,signatures,budget.signature)) {
                        throw JSONRPCError(RPC_VERIFY_ERROR,"Early audit answer differs from its committed sample");
                    }
                    if (kzg) {
                        const WireBudget limits{budget.maximum_script_bytes,1,budget.signature};
                        const EarlyAuditReceipt terms{*report,anchor->GetBlockHash(),*challenger,*nonce,
                            *pledge,{},std::move(actors),std::move(signatures)};
                        const kzg_preview::CompactEarlyReceipt compact{terms,*wire};
                        const auto encoded=kzg_preview::EncodeCompactEarlyReceipt(compact,limits);
                        if (!encoded) throw JSONRPCError(RPC_INVALID_PARAMETER,"Compact receipt exceeds wire budget");
                        if (!params[7].isNull()) {
                            const auto received=ReadNativeGoldScript(params[7],limits.payload_bytes);
                            if (!received || !std::ranges::equal(*received,*encoded))
                                throw JSONRPCError(RPC_VERIFY_ERROR,"Compact receipt differs from verified evidence");
                        }
                        result.pushKV("answers_verified",true);
                        result.pushKV("compact_counts_opening_verified",true);
                        result.pushKV("receipt_hex",HexStr(*encoded));
                        result.pushKV("witness_reservation",GoldAuditWitnessReservation(*encoded).GetHex());
                    } else {
                    const WireBudget limits{budget.maximum_script_bytes,1,budget.signature};
                    const EarlyAuditReceipt receipt{*report,anchor->GetBlockHash(),*challenger,*nonce,
                        *pledge,std::move(opening),std::move(actors),std::move(signatures)};
                    const auto encoded = EncodeEarlyAuditReceipt(receipt,limits);
                    if (!encoded) throw JSONRPCError(RPC_INVALID_PARAMETER,"Early audit receipt exceeds its wire budget");
                    if (!params[7].isNull()) {
                        const auto wire_receipt = ReadNativeGoldScript(params[7],limits.payload_bytes);
                        const auto decoded = wire_receipt ? DecodeEarlyAuditReceipt(*wire_receipt,limits) : std::nullopt;
                        if (!decoded) {
                            throw JSONRPCError(RPC_INVALID_PARAMETER,"Malformed early audit receipt");
                        }
                        const auto verified = VerifyEarlyReceiptProof(chain,*decoded,limits.scripts);
                        if (!verified || verified->seed != *seed || verified->indices != indices ||
                            !std::ranges::equal(*wire_receipt,*encoded)) {
                            throw JSONRPCError(RPC_VERIFY_ERROR,"Early audit receipt differs from the verified evidence");
                        }
                    }
                    result.pushKV("answers_verified", true);
                    result.pushKV("receipt_hex", HexStr(*encoded));
                    result.pushKV("witness_reservation", GoldAuditWitnessReservation(*encoded).GetHex());
                    }
                }
            }
            for (const auto& slot : samples) {
                UniValue centiles{UniValue::VARR};
                for (auto centile : slot) centiles.push_back(uint64_t(centile));
                slots.push_back(std::move(centiles));
            }
            result.pushKV("head_hash",tip.GetBlockHash().GetHex());
            result.pushKV("challenge_anchor",anchor->GetBlockHash().GetHex());
            result.pushKV("request_id",report->request.GetHex());
            result.pushKV("report_id",uint256{identity}.GetHex());
            result.pushKV("seal",EarlyAuditSeal(scope,*nonce).GetHex());
            result.pushKV("audit_seed",seed->GetHex());
            result.pushKV("centiles",std::move(slots));
            result.pushKV("registered_operators",registered);
            return result;
        }
    };
}

RPCMethod pgnpreviewgoldauditstatement()
{
    return RPCMethod{
        "pgnpreviewgoldauditstatement", "Derive the public fields of a private Gold audit proof experiment.",
        {{"head_hash", RPCArg::Type::STR_HEX, RPCArg::Optional::NO, "Exact active chain tip"},
         {"seed_height", RPCArg::Type::NUM, RPCArg::Optional::NO, "Accepted Gold block carrying the seed"},
         {"rows", RPCArg::Type::STR_HEX, RPCArg::Optional::NO, "Eight 96-byte public report rows in request order"}},
        RPCResult{RPCResult::Type::OBJ_DYN, "", "Fields reconstructed from public chain data", {
            {RPCResult::Type::ELISION, "", "Keyed public proof inputs"}}},
        RPCExamples{""}, [](const RPCMethod&, const JSONRPCRequest& request) -> UniValue {
            using boost::multiprecision::cpp_int;
            constexpr size_t row_count = 8;
            constexpr size_t hash_size = 32;
            constexpr size_t row_bytes = 3 * hash_size;
            static const cpp_int field{"21888242871839275222246405745257275088548364400416034343698204186575808495617"};
            constexpr char context_domain[] = "PGN/GOLD/COMPACT-AUDIT-CONTEXT/1";

            auto& manager = EnsureAnyChainman(request.context);
            LOCK(cs_main);
            RequireNative(manager);
            const auto& tip = Tip(manager);
            const auto& chain = manager.GetConsensus().hashGenesisBlock;
            if (!NativeArchiveFreeGold(chain) || GoldAuditCentiles != 4) {
                throw JSONRPCError(RPC_MISC_ERROR, "The private four-centile Gold proof profile is inactive");
            }
            if (request.params[0].get_str() != tip.GetBlockHash().GetHex()) {
                throw JSONRPCError(RPC_VERIFY_ERROR, "The accepted tip changed");
            }
            const int32_t seed_height = request.params[1].getInt<int32_t>();
            const auto* seed = seed_height > 0 && seed_height <= tip.nHeight ? tip.GetAncestor(seed_height) : nullptr;
            if (!seed) {
                throw JSONRPCError(RPC_INVALID_PARAMETER, "The seed height is outside the accepted chain");
            }
            const uint256& seed_block = seed->GetBlockHash();
            const auto fact = manager.ActiveChainstate().CoinsTip().GetPgnFact(
                compact_gold_audit::GoldSeedFactKey(chain, seed_block));
            if (!fact || fact->block != seed_block) {
                throw JSONRPCError(RPC_VERIFY_ERROR, "The block has no verified Gold audit seed");
            }

            const auto rows = ReadNativeGoldScript(request.params[2], row_count * row_bytes);
            if (!rows || rows->size() != row_count * row_bytes) {
                throw JSONRPCError(RPC_INVALID_PARAMETER, "Expected eight canonical public proof rows");
            }
            const auto scalar = [](std::span<const uint8_t> bytes) {
                cpp_int result{};
                for (const uint8_t byte : bytes) {
                    result = (result << 8) + byte;
                }
                return result;
            };
            const auto chain_bytes = ParseHex(chain.GetHex());
            const auto seed_bytes = ParseHex(seed_block.GetHex());
            UniValue contexts{UniValue::VARR}, roots{UniValue::VARR}, digests{UniValue::VARR}, samples{UniValue::VARR};
            std::array<uint8_t, hash_size> previous{};
            const std::span<const uint8_t> encoded{rows->data(), rows->size()};
            for (size_t i = 0; i < row_count; ++i) {
                const auto row = encoded.subspan(i * row_bytes, row_bytes);
                const auto id = row.first(hash_size);
                const auto root = row.subspan(hash_size, hash_size);
                const auto digest = row.last(hash_size);
                if (!std::ranges::lexicographical_compare(previous, id)) {
                    throw JSONRPCError(RPC_INVALID_PARAMETER, "Gold report request order is invalid");
                }
                std::ranges::copy(id, previous.begin());
                const cpp_int root_scalar = scalar(root);
                const cpp_int digest_scalar = scalar(digest);
                if (root_scalar <= 0 || root_scalar >= field || digest_scalar <= 0 || digest_scalar >= field) {
                    throw JSONRPCError(RPC_INVALID_PARAMETER, "Noncanonical audit field element");
                }
                std::array<uint8_t, hash_size> context_hash;
                CSHA256{}.Write(reinterpret_cast<const uint8_t*>(context_domain), sizeof(context_domain))
                    .Write(chain_bytes.data(), chain_bytes.size())
                    .Write(id.data(), id.size())
                    .Write(seed_bytes.data(), seed_bytes.size())
                    .Finalize(context_hash.data());
                const cpp_int context = scalar(context_hash) % field;
                contexts.push_back(context.convert_to<std::string>());
                roots.push_back(root_scalar.convert_to<std::string>());
                digests.push_back(digest_scalar.convert_to<std::string>());
                UniValue indices{UniValue::VARR};
                for (const auto& slot : NativeAuditPartitions<4>(uint256{root}, fact->work)) {
                    for (const auto index : slot) {
                        indices.push_back(static_cast<uint64_t>(index));
                    }
                }
                samples.push_back(std::move(indices));
            }
            UniValue result{UniValue::VOBJ};
            result.pushKV("context", std::move(contexts));
            result.pushKV("report_root", std::move(roots));
            result.pushKV("audited_digest", std::move(digests));
            result.pushKV("indices", std::move(samples));
            return result;
        }
    };
}

