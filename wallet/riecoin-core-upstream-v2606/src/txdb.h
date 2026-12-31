// Copyright (c) 2009-2010 Satoshi Nakamoto
// Copyright (c) 2009-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_TXDB_H
#define BITCOIN_TXDB_H

#include <coins.h>
#include <dbwrapper.h>
#include <kernel/caches.h>
#include <kernel/cs_main.h>
#include <pgn/issuance_chainstate.h>
#include <sync.h>
#include <util/fs.h>

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <vector>

class COutPoint;
class uint256;

//! User-controlled performance and debug options.
struct CoinsViewOptions {
    //! Maximum database write batch size in bytes.
    size_t batch_write_bytes{DEFAULT_DB_CACHE_BATCH};
    //! If non-zero, randomly exit when the database is flushed with (1/ratio) probability.
    int simulate_crash_ratio{0};
};

/** CCoinsView backed by the coin database (chainstate/) */
class CCoinsViewDB final : public CCoinsView
{
protected:
    DBParams m_db_params;
    CoinsViewOptions m_options;
    std::unique_ptr<CDBWrapper> m_db;
    // Every fact read first proves that the registry is whole, with nine database reads. Nothing but this object writes
    // the database, so the proof holds until its next write; a block reads hundreds of facts.
    class PgnHeadWrite;
    mutable std::mutex m_pgn_head_mutex;
    mutable std::optional<pgn::core::FactHead> m_pgn_head;
    mutable uint64_t m_pgn_head_writes{0};
    // What the database answered since that write: one block asks for the same facts several times.
    static constexpr size_t PgnFactsKept{1 << 15};
    mutable std::map<uint256, std::optional<pgn::core::FactClaim>> m_pgn_facts_read;
    std::optional<pgn::core::FactHead> ReadPgnFactHead() const;
public:
    explicit CCoinsViewDB(DBParams db_params, CoinsViewOptions options);

    std::optional<Coin> GetCoin(const COutPoint& outpoint) const override;
    std::optional<Coin> PeekCoin(const COutPoint& outpoint) const override;
    bool HaveCoin(const COutPoint& outpoint) const override;
    uint256 GetBestBlock() const override;
    std::vector<uint256> GetHeadBlocks() const override;
    std::optional<pgn::core::FactHead> GetPgnFactHead() const override;
    std::optional<pgn::core::FactCommit> GetPendingPgnFactCommit() const override;
    std::optional<pgn::core::FactHead> GetPgnFactHistoryAnchor() const override;
    std::optional<pgn::core::FactCommit> GetPgnFactForward(const uint256& tip) const override;
    std::optional<pgn::core::FactHistoryTrail> GetPendingPgnFactHistory() const override;
    std::optional<pgn::core::FactClaim> GetPgnFact(const uint256& fact) const override;
    //! Strict committed snapshot; an interrupted PGN flush is not an absent/zero budget.
    std::optional<pgn::core::IssuanceSnapshot> GetPgnIssuanceState() const override;
    //! Exact stored replay payload, never recomputed from UTXO balances.
    std::optional<pgn::core::IssuanceCommit> GetPendingPgnIssuanceCommit() const;
    std::optional<pgn::core::IssuanceSnapshot> GetPgnIssuanceHistoryAnchor() const override;
    std::optional<pgn::core::IssuanceCommit> GetPgnIssuanceForward(const uint256& tip) const override;
    std::optional<pgn::core::IssuanceHistoryTrail> GetPendingPgnIssuanceHistory() const override;
    void BatchWrite(CoinsViewCacheCursor& cursor, const uint256& block_hash) override;
    std::unique_ptr<CCoinsViewCursor> Cursor() const override;

    //! Whether an unsupported database format is used.
    bool NeedsUpgrade();
    size_t EstimateSize() const override;

    //! Dynamically alter the underlying leveldb cache size.
    void ResizeCache(size_t new_cache_size) EXCLUSIVE_LOCKS_REQUIRED(cs_main);
};

#endif // BITCOIN_TXDB_H
