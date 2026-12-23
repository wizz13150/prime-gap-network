// MIT. Authenticated cache only, never an authoritative consensus database.
#pragma once
#include <pgn/ticket_request_confirmation.h>
#include <dbwrapper.h>

#include <deque>

class ChainstateManager;

namespace pgn::core {
struct RequestHistoryArchiveBudget {size_t coinbase_bytes,proof_bytes;};
enum class RequestArchiveVerdict {Stored,AlreadyStored,Authenticated,Missing,InvalidParent,InvalidProof,BudgetExceeded,Conflict};
struct RequestArchiveRead {RequestArchiveVerdict verdict;std::optional<VerifiedNativeRequestBlock> block;};
struct NativeReplayCheckpointPin {uint256 key;size_t bytes{};std::array<unsigned char,32> digest;};
enum class ReplayCacheStorage {Persistent, MemoryOnly};
class NativeRequestHistoryArchive {
    mutable CDBWrapper m_db;
    const ChainstateManager* m_block_source{};
    // The records authenticated last by this process, under the hash of their block, oldest first. One Gold block
    // reads the same few blocks before it many times.
    struct Authenticated {VerifiedNativeRequestBlock block;size_t bytes;};
    static constexpr size_t AUTHENTICATED_BYTES{32*1024*1024},AUTHENTICATED_BLOCKS{256};
    mutable std::deque<Authenticated> m_authenticated;
    mutable size_t m_authenticated_bytes{};
public:
    void SetBlockSource(const ChainstateManager& source) { m_block_source=&source; }
    const ChainstateManager* BlockSource() const { return m_block_source; }
    // Auxiliary, process-authenticated replay checkpoints. Exactly one latest
    // value per codec; these are never accepted as chain evidence on restart.
    size_t StoreReplayCheckpoint(uint8_t codec,std::span<const unsigned char>,
        std::span<const NativeReplayCheckpointPin> next,std::span<const NativeReplayCheckpointPin> prior)const;
    std::optional<std::vector<unsigned char>> LoadReplayCheckpoint(uint8_t codec,
        std::span<const NativeReplayCheckpointPin>)const;
    bool StoreCompactAuditOpenings(const uint256&, const std::array<unsigned char, 32>&,
        const std::vector<unsigned char>&) const;
    std::optional<std::vector<unsigned char>> LoadCompactAuditOpenings(const uint256&,
        const std::array<unsigned char, 32>&) const;
    // Explicit separate path/cache budget. No wipe flag or background service.
    NativeRequestHistoryArchive(fs::path path,size_t cache_bytes);
    RequestArchiveVerdict Store(const CCoinsView&,const CBlockIndex&,const VerifiedNativeRequestBlock&,
        std::span<const unsigned char> compact_proof,RequestHistoryArchiveBudget);
    // Native accepted-block ingestion: authenticates the full transaction root
    // and builds the maintained coinbase proof itself. No caller-selected
    // request subset or externally asserted inclusion flag enters the cache.
    RequestArchiveVerdict StoreBlock(const CCoinsView&,const CBlockIndex&,int32_t height,
        const CBlock&,RequestHistoryArchiveBudget);
    // Selects the block hash from ACTUAL current native ancestry, never an
    // archive-supplied head. Reauthenticates every present record on reopen.
    // Missing is NOT empty batch or known request absence. DB errors propagate.
    RequestArchiveRead Load(const CCoinsView&,const CBlockIndex&,int32_t height,RequestHistoryArchiveBudget)const;
};
// Immutable archive retains orphaned records, while current-branch lookup never
// adopts them. Separate cache is NOT atomic CCoinsView/UTXO request-registry
// persistence or chain admission. Unsupported cache sizes need full-block path,
// not a new network cap. Non-witness coinbase body is authenticated by txid;
// request signature bytes are IN its outputs, not its transaction witness.
}
