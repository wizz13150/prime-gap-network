        if (!pblock->vtx.empty() && pblock->vtx.front()) {
            const auto root = pgn::core::CompactAuditOpeningCommitment(*pblock->vtx.front());
            if (root) {
                const bool fetch = WITH_LOCK(cs_main, {
                    const auto* tip = m_chainman.ActiveTip();
                    const auto* archive = m_chainman.ActiveChainstate().PgnRequestHistory();
                    const auto& chain = m_chainman.GetConsensus().hashGenesisBlock;
                    return tip && archive && tip->GetBlockHash() == pblock->hashPrevBlock &&
                        pgn::core::CompactAuditOpeningActive(chain, *tip) &&
                        (requested_native_body || IsBlockRequested(hash)) &&
                        !archive->LoadCompactAuditOpenings(chain, *root).has_value();
                });
                if (fetch) {
                    if (peer.m_pgn_opening_block &&
                        peer.m_pgn_opening_block->hashPrevBlock != pblock->hashPrevBlock)
                        peer.m_pgn_opening_block.reset();
                    if (peer.m_pgn_opening_block) return;
                    peer.m_pgn_opening_block = pblock;
                    peer.m_pgn_opening_root = *root;
                    peer.m_pgn_opening_requested_at = NodeClock::now();
                    MakeAndPushMessage(pfrom, "getpgnaudpf", hash, *root);
                    return;
                }
            }
        }
