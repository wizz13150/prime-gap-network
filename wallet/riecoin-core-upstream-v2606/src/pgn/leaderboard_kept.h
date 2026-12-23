// Copyright (c) 2026 The PGN developers. MIT.
// The leaderboard projection between two starts of the node. Projection only: never consensus or admission.
//
// Alex, 23 Dec 2026: every start read the whole chain again, and the wait grew with it. This file holds the all-time
// projection, to which the next blocks are added, and the records of the recent blocks for the calendar periods: a
// start reads the new blocks alone, whatever the length of the chain. A file that is missing, damaged, of another chain
// or of another projection version is ignored and the chain is read as before. Every kept fact is used only while its
// block hash stands on the active chain.
#pragma once
#include <hash.h>
#include <pgn/leaderboard_gold_records.h>
#include <pgn/native_leaderboard.h>
#include <serialize.h>
#include <streams.h>
#include <util/fs.h>
#include <util/fs_helpers.h>
#include <cstdio>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace pgn::core {
// Raise the last digit when what a block tells the leaderboard is worked out differently.
inline constexpr std::string_view KeptLeaderboardVersion{"PGN-LEADERBOARD-KEPT-1"};
inline constexpr size_t KeptLeaderboardMaximumBytes = 64 * 1024 * 1024;

struct KeptLeaderboard {
    std::shared_ptr<const NativeLeaderboardSnapshot> total; // bindings and Gold records alone: never answered as a page
    LeaderboardGoldRecordCache records;
};

inline std::vector<std::byte> PackKeptLeaderboard(const NativeLeaderboardSnapshot& total,const LeaderboardGoldRecordCache& records){
    if(total.window.utc_start||!total.gold_public_records)throw std::invalid_argument("Only the all-time Gold projection is kept");
    DataStream out;
    out<<std::string{KeptLeaderboardVersion}<<total.genesis<<total.tip<<total.height;
    WriteCompactSize(out,total.bindings.size());
    for(const auto& [script,binding]:total.bindings)out<<script<<binding.operator_id<<binding.height;
    uint64_t rows{};
    for(const auto& row:total.rows)rows+=row.rosettes.largest_gap!=0;
    WriteCompactSize(out,rows);
    for(const auto& row:total.rows)if(row.rosettes.largest_gap){
        const auto& r=row.rosettes;
        out<<row.operator_id<<row.last_activity_height<<row.signing_scripts;
        for(const auto count:r.counts)out<<count;
        for(const bool complete:r.complete)out<<uint8_t(complete);
        out<<r.largest_gap<<r.largest_gap_merit_hundredths<<uint8_t(r.largest_gap_complete)<<uint8_t(r.largest_gap_merit_above_40);
    }
    WriteCompactSize(out,records.Size());
    records.ForEach([&](int32_t height,const uint256& hash,const std::vector<LeaderboardGoldRecord>& block){
        out<<height<<hash;WriteCompactSize(out,block.size());
        for(const auto& record:block)out<<record.owner<<record.identity_height<<record.gap<<record.merit.hundredths
            <<uint8_t(record.merit.above_40)<<record.tier<<uint8_t(record.q);
    });
    std::vector<std::byte> bytes(out.begin(),out.end());
    const auto seal=Hash(bytes);
    const auto* seal_bytes=reinterpret_cast<const std::byte*>(seal.begin());
    bytes.insert(bytes.end(),seal_bytes,seal_bytes+uint256::size());
    return bytes;
}
inline std::optional<KeptLeaderboard> UnpackKeptLeaderboard(const std::vector<std::byte>& bytes,const uint256& genesis,const void* chainstate){
    if(bytes.size()<=uint256::size()||bytes.size()>KeptLeaderboardMaximumBytes)return {};
    const std::vector<std::byte> body(bytes.begin(),bytes.end()-uint256::size());
    if(!std::equal(bytes.end()-uint256::size(),bytes.end(),reinterpret_cast<const std::byte*>(Hash(body).begin())))return {};
    try{
        DataStream in{body};KeptLeaderboard kept;auto total=std::make_shared<NativeLeaderboardSnapshot>();
        std::string version;in>>version;if(version!=KeptLeaderboardVersion)return {};
        in>>total->genesis>>total->tip>>total->height;
        if(total->genesis!=genesis||total->height<1)return {};
        total->chainstate=chainstate;total->gold_public_records=true;
        const auto flag=[&]{uint8_t value;in>>value;if(value>1)throw std::ios_base::failure("Kept leaderboard flag");return value==1;};
        for(auto left=ReadCompactSize(in);left;--left){
            Bytes script;LeaderboardBinding binding;in>>script>>binding.operator_id>>binding.height;
            if(binding.height>total->height)return {};
            LeaderboardBind(total->bindings,script,binding.operator_id,binding.height);
        }
        for(auto left=ReadCompactSize(in);left;--left){
            NativeLeaderboardRow row;auto& r=row.rosettes;
            in>>row.operator_id>>row.last_activity_height>>row.signing_scripts;
            for(auto& count:r.counts)in>>count;
            for(auto& complete:r.complete)complete=flag();
            in>>r.largest_gap>>r.largest_gap_merit_hundredths;
            r.largest_gap_complete=flag();r.largest_gap_merit_above_40=flag();
            if(row.last_activity_height>total->height||!r.largest_gap)return {};
            total->rows.push_back(std::move(row));
        }
        for(auto left=ReadCompactSize(in);left;--left){
            int32_t height;uint256 hash;in>>height>>hash;
            if(height<1||height>total->height)return {};
            std::vector<LeaderboardGoldRecord> block;
            for(auto records=ReadCompactSize(in);records;--records){
                LeaderboardGoldRecord record;uint8_t q;
                in>>record.owner>>record.identity_height>>record.gap>>record.merit.hundredths;
                record.merit.above_40=flag();in>>record.tier>>q;
                if(record.tier<1||record.tier>4||q>uint8_t(MeritDecision::Indeterminate))return {};
                record.q=MeritDecision(q);block.push_back(std::move(record));
            }
            kept.records.Keep(height,hash,std::make_shared<const std::vector<LeaderboardGoldRecord>>(std::move(block)));
        }
        if(!in.empty())return {};
        kept.total=std::move(total);
        return kept;
    }catch(const std::exception&){return {};}
}
inline std::optional<KeptLeaderboard> ReadKeptLeaderboard(const fs::path& path,const uint256& genesis,const void* chainstate){
    std::unique_ptr<FILE,int(*)(FILE*)> file{fsbridge::fopen(path,"rb"),&std::fclose};
    if(!file)return {};
    std::vector<std::byte> bytes;std::array<std::byte,65536> part;
    for(size_t got;(got=std::fread(part.data(),1,part.size(),file.get()))>0;){
        bytes.insert(bytes.end(),part.begin(),part.begin()+got);
        if(bytes.size()>KeptLeaderboardMaximumBytes)return {};
    }
    return UnpackKeptLeaderboard(bytes,genesis,chainstate);
}
inline bool WriteKeptLeaderboard(const fs::path& path,const std::vector<std::byte>& bytes){
    if(bytes.size()>KeptLeaderboardMaximumBytes)return false;
    const fs::path fresh=path+".new";
    {
        std::unique_ptr<FILE,int(*)(FILE*)> file{fsbridge::fopen(fresh,"wb"),&std::fclose};
        if(!file||std::fwrite(bytes.data(),1,bytes.size(),file.get())!=bytes.size()||!FileCommit(file.get()))return false;
    }
    return RenameOver(fresh,path);
}
} // namespace pgn::core
