// Copyright (c) 2026 The PGN developers. MIT.
RPCMethod getpgnrosetteclaims()
{
    return RPCMethod{"getpgnrosetteclaims","Verify near-miss claims at an exact accepted Gold tip.",{
        {"head_hash",RPCArg::Type::STR_HEX,RPCArg::Optional::NO,"Current Gold tip"},
        {"claims",RPCArg::Type::STR_HEX,RPCArg::Optional::NO,"Canonical Gold rosette claim output"}},
        RPCResult{RPCResult::Type::OBJ_DYN,"","Verified claim identities and canonical claim bytes",
            {{RPCResult::Type::ELISION,"","Verified in native chainstate"}}},RPCExamples{""},
        [](const RPCMethod&,const JSONRPCRequest& request) -> UniValue {
            auto& manager=EnsureAnyChainman(request.context);
            LOCK(cs_main);
            RequireNative(manager);
            const auto& tip=Tip(manager);
            const auto chain=manager.GetConsensus().hashGenesisBlock;
            const auto expected=uint256::FromHex(request.params[0].get_str());
            if (!NativeArchiveFreeGold(chain) || !expected || *expected!=tip.GetBlockHash())
                throw JSONRPCError(RPC_VERIFY_ERROR,"Rosette claim tip is unavailable");

            auto& view=manager.ActiveChainstate().CoinsTip();
            const auto history=ReadOwnHistory(manager);
            const auto& budget=*manager.m_options.pgn_candidate_science_budget;
            const GoldRosetteClaimBudget limits{budget.maximum_payload_bytes,budget.maximum_coinbase_outputs,
                budget.maximum_payload_bytes,budget.maximum_payload_bytes,NativeGoldFollowupsActive(chain,tip,budget)};
            const auto script=ReadNativeGoldScript(request.params[1],budget.maximum_script_bytes);
            CMutableTransaction candidate;
            candidate.vin.resize(1);
            if (!script) throw JSONRPCError(RPC_INVALID_PARAMETER,"A rosette claim output is required");
            candidate.vout.emplace_back(0,*script);
            const CTransaction carrier{candidate};
            const auto encoded=ReadGoldRosetteOutputs(carrier,limits);
            if (!encoded || encoded->Claims().empty())
                throw JSONRPCError(RPC_INVALID_PARAMETER,"Invalid rosette claim encoding");
            const auto audits=ReadRpcAuditLedger(manager,history,tip);
            if (!audits) throw JSONRPCError(RPC_VERIFY_ERROR,"Authenticated audit history unavailable");
            const auto verified=VerifyNativeGoldRosetteClaims(carrier,tip,*audits,limits,[&](const CBlockIndex& earlier,int64_t waited) {
                return ReadChainSciencePolicy(view,earlier,history.archive,budget.schedule.archive,budget.policy,
                    &budget.schedule,&budget.signature,ReplayCacheStorage::MemoryOnly,&tip,waited).policy;
            });
            if (!verified) throw JSONRPCError(RPC_VERIFY_ERROR,"Rosette claim does not match settled audit history");
            const bool one_payment=OnePaymentPerGap(GoldChainRulesFor(chain),tip.GetMedianTimePast());
            UniValue items{UniValue::VARR};
            for (size_t i=0;i<verified->size();++i) {
                const auto& item=verified->at(i);
                const auto bytes=EncodeGoldRosetteClaims(std::span{encoded->Claims()}.subspan(i,1),limits);
                if (!bytes) throw JSONRPCError(RPC_INTERNAL_ERROR,"Verified rosette claim could not be encoded");
                auto accepted=view.GetPgnFact(GoldRosetteFactKey(chain,item.claim.gap_id));
                if (!accepted && one_payment) accepted=view.GetPgnFact(item.claim.gap_id);
                UniValue row{UniValue::VOBJ};
                row.pushKV("gap",item.claim.gap_id.GetHex());
                row.pushKV("request",item.request.GetHex());
                row.pushKV("entry",HexStr(std::span{*bytes}.subspan(rosette_wire::Domain.size()+2)));
                row.pushKV("confirmed",accepted.has_value());
                items.push_back(row);
            }
            UniValue result{UniValue::VOBJ};
            result.pushKV("head",tip.GetBlockHash().GetHex());
            result.pushKV("claims",items);
            return result;
        }};
}
