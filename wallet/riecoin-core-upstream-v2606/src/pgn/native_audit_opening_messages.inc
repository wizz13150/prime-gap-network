    // A peer requests the witness only for the block already occupying its
    // full-body slot. Native block serialization and requests are unchanged.
    if (msg_type == "getpgnaudpf") {
        if (vRecv.size() != 64) return;
        uint256 block_hash;
        pgn::core::CompactAuditOpeningRoot requested;
        vRecv >> block_hash >> requested;
        std::optional<pgn::core::Bytes> payload;
        {
            LOCK(cs_main);
            const auto& budget = m_chainman.m_options.pgn_candidate_science_budget;
            auto& active = m_chainman.ActiveChainstate();
            const auto* tip = m_chainman.ActiveTip();
            const auto* index = m_chainman.m_blockman.LookupBlockIndex(block_hash);
            const auto* archive = active.PgnRequestHistory();
            if (!budget || !tip || !index || !index->pprev || !archive ||
                !pgn::core::CompactAuditOpeningActive(m_chainman.GetConsensus().hashGenesisBlock, *index->pprev) ||
                !m_chainman.ActiveChain().Contains(*index) || !index->IsValid(BLOCK_VALID_SCRIPTS)) return;
            const auto verified = archive->Load(active.CoinsTip(), *tip, index->nHeight, budget->schedule.archive);
            if (!verified.block) return;
            const auto root = pgn::core::CompactAuditOpeningCommitment(*verified.block->Coinbase());
            if (root != std::optional{requested}) return;
            auto bytes = archive->LoadCompactAuditOpenings(verified.block->Chain(), requested);
            const auto detached = pgn::core::IsDetachedAuditSettlement(*verified.block->Coinbase());
            if (!bytes || bytes->size() > pgn::core::CompactAuditOpeningMaxBytes ||
                pgn::core::HashCompactAuditOpenings(verified.block->Chain(), index->pprev->GetBlockHash(), *bytes,
                    detached) != requested)
                return;
            payload = std::move(bytes);
        }
        MakeAndPushMessage(pfrom, "pgnaudproof", block_hash, requested, *payload);
        return;
    }

    if (msg_type == "pgnaudproof") {
        if (!peer.m_pgn_opening_block || vRecv.size() > pgn::core::CompactAuditOpeningMaxBytes + 69) return;
        uint256 block_hash;
        pgn::core::CompactAuditOpeningRoot offered;
        vRecv >> block_hash >> offered;
        if (block_hash != peer.m_pgn_opening_block->GetHash() || offered != peer.m_pgn_opening_root) return;
        const auto count = ReadCompactSize(vRecv);
        if (count == 0 || count != vRecv.size() || count > pgn::core::CompactAuditOpeningMaxBytes) return;
        pgn::core::Bytes bytes(count);
        vRecv.read(std::as_writable_bytes(std::span{bytes}));
        auto held = std::move(peer.m_pgn_opening_block);
        bool retained = false;
        {
            LOCK(cs_main);
            const auto& budget = m_chainman.m_options.pgn_candidate_science_budget;
            auto& active = m_chainman.ActiveChainstate();
            const auto* tip = m_chainman.ActiveTip();
            const auto* archive = active.PgnRequestHistory();
            const auto& chain = m_chainman.GetConsensus().hashGenesisBlock;
            const bool detached = pgn::core::IsDetachedAuditSettlement(*held->vtx.front());
            if (budget && archive && tip && held->hashPrevBlock == tip->GetBlockHash() &&
                pgn::core::CompactAuditOpeningActive(chain, *tip) &&
                offered == pgn::core::HashCompactAuditOpenings(chain, held->hashPrevBlock, bytes, detached)) {
                const bool verified = detached
                    ? pgn::core::VerifyNativeDetachedAuditBlock(active.CoinsTip(), *tip, *held, *archive,
                        budget->policy, budget->schedule, budget->signature, bytes)
                    : bool(pgn::core::audit_opening_candidate::VerifyAuditOpeningBlock(active.CoinsTip(), *tip,
                        *held, *archive, budget->policy, budget->schedule, budget->signature,
                        std::as_bytes(std::span{bytes}), pgn::core::CompactAuditOpeningMaxBytes));
                if (verified) retained = archive->StoreCompactAuditOpenings(chain, offered, bytes);
            }
        }
        if (!retained) {
            pfrom.fDisconnect = true;
            return;
        }
        // With the proof durably bound, return to the normal body path and
        // release the exact same request only if native admission succeeds.
        DataStream body;
        body << TX_WITH_WITNESS(*held);
        ProcessMessage(peer, pfrom, NetMsgType::BLOCK, body, time_received, interruptMsgProc);
        return;
    }
