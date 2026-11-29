RPCMethod pgnpreviewauditcandidate()
{
    return RPCMethod{"pgnpreviewauditcandidate",
        "Verify a private detached-audit candidate against this node's active parent.",
        {{"block", RPCArg::Type::STR_HEX, RPCArg::Optional::NO, "Serialized candidate block"},
         {"witness", RPCArg::Type::STR_HEX, RPCArg::Optional::OMITTED, "Detached audit witness"},
         {"operation", RPCArg::Type::STR, RPCArg::Default{"verify"}, "verify, retain or fetch"}},
        RPCResult{RPCResult::Type::OBJ, "", "Private verification receipt", {
            {RPCResult::Type::STR, "status", "Candidate or data-availability status"},
            {RPCResult::Type::STR_HEX, "parent", "Authenticated current parent"},
            {RPCResult::Type::STR_HEX, "commitment", true, "Expected witness commitment"},
            {RPCResult::Type::STR_HEX, "witness", true, "Previously verified witness for this candidate"}}},
        RPCExamples{""},
        [](const RPCMethod&, const JSONRPCRequest& request) -> UniValue {
            using namespace pgn::core::audit_opening_candidate;
            constexpr size_t max_block_bytes = 4'000'000;
            constexpr size_t max_witness_bytes = 1 << 20;
            const std::string operation = request.params[2].isNull() ? "verify" : request.params[2].get_str();
            if (operation != "verify" && operation != "retain" && operation != "fetch")
                throw JSONRPCError(RPC_INVALID_PARAMETER, "Unknown candidate proof operation");
            const auto& block_hex = request.params[0].get_str();
            if (block_hex.empty() || block_hex.size() > 2 * max_block_bytes || !IsHex(block_hex))
                throw JSONRPCError(RPC_INVALID_PARAMETER, "Candidate block encoding is invalid");
            CBlock block;
            if (!DecodeHexBlk(block, block_hex))
                throw JSONRPCError(RPC_DESERIALIZATION_ERROR, "Could not decode the candidate block");
            Bytes witness;
            if (!request.params[1].isNull()) {
                const auto& encoded = request.params[1].get_str();
                if (encoded.size() > 2 * max_witness_bytes || !IsHex(encoded))
                    throw JSONRPCError(RPC_INVALID_PARAMETER, "Candidate audit witness encoding is invalid");
                witness = ParseHex(encoded);
            }
            if ((operation == "fetch" && !witness.empty()) || (operation == "retain" && witness.empty()))
                throw JSONRPCError(RPC_INVALID_PARAMETER, "Candidate proof does not match operation");
            auto& manager = EnsureAnyChainman(request.context);
            LOCK(cs_main);
            RequireNative(manager);
            const auto& tip = Tip(manager);
            auto& active = manager.ActiveChainstate();
            const auto* archive = active.PgnRequestHistory();
            const auto& budget = *manager.m_options.pgn_candidate_science_budget;
            auto check_input=std::as_bytes(std::span{witness});
#ifdef PGN_PREVIEW_PLANNED_SETTLEMENT
            const bool planned=!witness.empty()&&witness.front()==0;
            if(planned)check_input={};
#endif
            auto checked = archive ? CheckDetachedAuditBlock(active.CoinsTip(), tip, block, *archive,
                budget.policy, budget.schedule, budget.signature, check_input, max_witness_bytes)
                : DetachedAuditBlockCheck{DetachedAuditBlockStatus::HistoryUnavailable, {}, {}};
#ifdef PGN_PREVIEW_PLANNED_SETTLEMENT
            if(planned&&archive&&checked.status==DetachedAuditBlockStatus::WaitingForWitness){
                const auto& chain=manager.GetConsensus().hashGenesisBlock;
                if(checked.commitment!=std::optional{
                       HashCompactAuditOpenings(chain,tip.GetBlockHash(),witness,true)}){
                    checked.status=DetachedAuditBlockStatus::WrongWitness;
                }else{
                    const bool verified=CompactAuditOpeningActive(chain,tip)&&
                        VerifyNativeDetachedAuditBlock(active.CoinsTip(),tip,block,*archive,budget.policy,
                                                       budget.schedule,budget.signature,witness);
                    checked.status=verified?DetachedAuditBlockStatus::Verified:DetachedAuditBlockStatus::InvalidCandidate;
                }
            }
#endif
            bool legacy = false;
            if (archive && checked.status == DetachedAuditBlockStatus::NoCommitment) {
                // Compatibility path for already signed C3 openings, used to
                // qualify the native verifier against immutable chain data.
                const auto old = ReadAuditOpeningBlockCommitment(block);
                if (old) {
                    legacy = true;
                    checked.commitment = old;
                    checked.status = witness.empty() ? DetachedAuditBlockStatus::WaitingForWitness
                                                     : DetachedAuditBlockStatus::WrongWitness;
                    const auto wire = std::as_bytes(std::span{witness});
                    const auto decoded = DecodeAuditOpeningWitness(wire, max_witness_bytes);
                    if (decoded && AuditOpeningCommitment(manager.GetConsensus().hashGenesisBlock,
                            tip.GetBlockHash(), *decoded) == *old) {
                        checked.ledger = VerifyAuditOpeningBlock(active.CoinsTip(), tip, block, *archive,
                            budget.policy, budget.schedule, budget.signature, wire, max_witness_bytes);
                        checked.status = checked.ledger ? DetachedAuditBlockStatus::Verified
                                                        : DetachedAuditBlockStatus::InvalidCandidate;
                    }
                }
            }
            std::string_view status;
            switch (checked.status) {
            case DetachedAuditBlockStatus::NoCommitment: status = "no_commitment"; break;
            case DetachedAuditBlockStatus::WaitingForWitness: status = "waiting_for_witness"; break;
            case DetachedAuditBlockStatus::WrongWitness: status = "wrong_witness"; break;
            case DetachedAuditBlockStatus::HistoryUnavailable: status = "history_unavailable"; break;
            case DetachedAuditBlockStatus::InvalidCandidate: status = "invalid_candidate"; break;
            case DetachedAuditBlockStatus::Verified: status = "verified"; break;
            }
            std::optional<Bytes> fetched;
            if (operation != "verify" && checked.commitment &&
                (checked.status == DetachedAuditBlockStatus::Verified ||
                 checked.status == DetachedAuditBlockStatus::WaitingForWitness)) {
#ifdef PGN_PREVIEW_COMPACT_ADMISSION
                if (CompactAuditOpeningActive(manager.GetConsensus().hashGenesisBlock, tip)) {
                    const auto& chain = manager.GetConsensus().hashGenesisBlock;
                    if (operation == "retain" && checked.status == DetachedAuditBlockStatus::Verified) {
                        if (!archive->StoreCompactAuditOpenings(chain, *checked.commitment, witness))
                            throw JSONRPCError(RPC_VERIFY_ERROR, "Could not retain the opening for admission");
                        status = "retained";
                    } else if (operation == "fetch" && checked.status == DetachedAuditBlockStatus::WaitingForWitness) {
                        fetched = archive->LoadCompactAuditOpenings(chain, *checked.commitment);
                        if (fetched && (fetched->empty() || fetched->size() > max_witness_bytes ||
                            HashCompactAuditOpenings(chain, tip.GetBlockHash(), *fetched, !legacy) != *checked.commitment))
                            fetched.reset();
                        if (fetched) status = "witness_available";
                    }
                } else
#endif
                {
                const auto path = EnsureAnyNodeContext(request.context).args->GetDataDirNet() / "pgn-audit-preview-witness";
                static fs::path opened;
                static std::unique_ptr<AuditOpeningWitnessArchive> retained;
                if (!retained || opened != path) {
                    retained = std::make_unique<AuditOpeningWitnessArchive>(path, 1 << 20);
                    opened = path;
                }
                const auto wire = std::as_bytes(std::span{witness});
                if (operation == "retain" && checked.status == DetachedAuditBlockStatus::Verified) {
                    const auto stored = legacy
                        ? retained->VerifyAndStore(active.CoinsTip(), tip, block, *archive,
                            budget.policy, budget.schedule, budget.signature, wire, max_witness_bytes)
                        : retained->VerifyAndStoreDetached(active.CoinsTip(), tip, block, *archive,
                            budget.policy, budget.schedule, budget.signature, wire, max_witness_bytes);
                    if (!stored) throw JSONRPCError(RPC_VERIFY_ERROR, "Could not retain the verified witness");
                    status = "retained";
                } else if (operation == "fetch" && checked.status == DetachedAuditBlockStatus::WaitingForWitness) {
                    const auto& chain = manager.GetConsensus().hashGenesisBlock;
                    fetched = retained->Read(chain, *checked.commitment, max_witness_bytes);
                    if (fetched) {
                        const auto stored_wire = std::as_bytes(std::span{*fetched});
                        if (legacy) {
                            const auto decoded = DecodeAuditOpeningWitness(stored_wire, max_witness_bytes);
                            if (!decoded || AuditOpeningCommitment(chain, tip.GetBlockHash(), *decoded) !=
                                    *checked.commitment) fetched.reset();
                        } else if (DetachedAuditBlockCommitment(chain, tip.GetBlockHash(), stored_wire) !=
                                   *checked.commitment) fetched.reset();
                    }
                    if (fetched) status = "witness_available";
                }
                }
            }
            UniValue out{UniValue::VOBJ};
            out.pushKV("status", std::string{status});
            out.pushKV("parent", tip.GetBlockHash().GetHex());
            if (checked.commitment) out.pushKV("commitment", HexStr(*checked.commitment));
            if (fetched) out.pushKV("witness", HexStr(*fetched));
            return out;
        }};
}
