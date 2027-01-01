// Copyright (c) 2026 The PGN developers. MIT.
#pragma once

#include <consensus/consensus.h>
#include <net.h>
#include <pgn/native_block_warmup.h>
#include <pgn/packed_block.h>
#include <primitives/block.h>
#include <util/threadpool.h>
#include <validation.h>

#include <algorithm>
#include <future>
#include <memory>
#include <optional>
#include <system_error>
#include <thread>
#include <vector>

namespace pgn {

// Reads the blocks that wait in the queue of a peer while the one before them is judged: unpacks them, makes their hashes
// and checks their signatures. It decides nothing. A block that cannot be read is left to the ordinary path, which reads
// the message itself and answers as it always did. At most one window of blocks at a time, each within the block limit.
class BlockAhead
{
    std::optional<ThreadPool> m_pool;
    bool m_started{false};

    static std::shared_ptr<CBlock> Make(const std::vector<unsigned char>& wire, bool packed, const std::vector<uint256>& asked, const uint256& chain,
                                        const core::NativeBlockScienceBudget& budget)
    {
        try {
            std::optional<std::vector<unsigned char>> plain;
            if (packed && !(plain = packed::Unpack(wire, MAX_BLOCK_SERIALIZED_SIZE))) return nullptr;
            DataStream stream{plain ? *plain : wire};
            auto block = std::make_shared<CBlock>();
            stream >> TX_WITH_WITNESS(*block);
            if (std::ranges::find(asked, block->GetHash()) == asked.end()) return nullptr;
            if (!IsBlockMutated(*block, /*check_witness_root=*/true)) {
                core::WarmBlockProofs(*block, chain, budget, nullptr);
                block->m_pgn_proofs_warm = true;
            }
            return block;
        } catch (...) {
            return nullptr;
        }
    }

public:
    // `asked`: the blocks this peer was asked for and has not delivered yet.
    void Read(CNetMessage& waiting, const std::shared_ptr<const std::vector<uint256>>& asked, const uint256& chain, const std::shared_ptr<const core::NativeBlockScienceBudget>& budget)
    {
        const bool packed{waiting.m_type == NetMsgType::PGNPACKED};
        if (waiting.m_block_ahead.valid() || (!packed && waiting.m_type != NetMsgType::BLOCK)) return;
        if (!m_started) {
            m_started = true;
            m_pool.emplace("blockahead");
            try {
                m_pool->Start(std::clamp<int>(int(std::thread::hardware_concurrency()) - 1, 1, 6));
            } catch (const std::system_error&) {
                m_pool.reset();
            }
        }
        if (!m_pool) return;
        const auto bytes = MakeUCharSpan(waiting.m_recv);
        auto made = m_pool->Submit([wire = std::vector<unsigned char>{bytes.begin(), bytes.end()}, packed, asked, chain, budget] {
            return Make(wire, packed, *asked, chain, *budget);
        });
        if (made) waiting.m_block_ahead = std::move(*made).share();
    }
};

} // namespace pgn
