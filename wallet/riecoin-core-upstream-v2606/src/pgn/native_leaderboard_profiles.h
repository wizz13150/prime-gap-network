// Copyright (c) 2026 The PGN developers. MIT.
#pragma once

#include <pgn/native_leaderboard.h>
#include <pgn/social_identity_certificate.h>

namespace pgn::core {

inline uint256 ActivityProfileId(const std::string& social_script)
{
    return *uint256::FromHex(social::identity::committed::ActivityProfileId(social_script));
}

inline void AddProfileCounter(uint64_t& total, uint64_t count)
{
    if (count > std::numeric_limits<uint64_t>::max() - total)
        throw std::overflow_error("Profile activity counter exhausted");
    total += count;
}

// Gold's archived leaderboard totals already count the accepted on-chain
// evidence once. Coalescing those rows changes display attribution only.
inline NativeLeaderboardSnapshot ProjectGoldActivityProfiles(
    const NativeLeaderboardSnapshot& native,
    const std::map<std::string,std::string>& current_profiles,
    const std::map<std::string,std::string>& profile_names)
{
    if (!native.gold_public_records)
        throw std::invalid_argument("Gold activity projection requires accepted Gold records");
    NativeLeaderboardSnapshot result{
        native.chainstate,native.genesis,native.tip,native.height,{}, {},native.window,true
    };
    std::map<uint256,NativeLeaderboardRow> profiles;
    for (const auto& source : native.rows) {
        const auto membership = current_profiles.find(source.operator_id.GetHex());
        if (membership == current_profiles.end()) {
            result.rows.push_back(source);
            continue;
        }
        const auto& script = membership->second;
        const auto id = ActivityProfileId(script);
        const auto [it,inserted] = profiles.try_emplace(id);
        auto& row = it->second;
        if (inserted) {
            row.operator_id = id;
            if (const auto name=profile_names.find(script); name!=profile_names.end())
                row.display_name = name->second;
        }
        AddProfileCounter(row.tickets_reported,source.tickets_reported);
        AddProfileCounter(row.tickets_validated,source.tickets_validated);
        AddProfileCounter(row.audits_finalized_valid,source.audits_finalized_valid);
        row.validated_search_positions += source.validated_search_positions;
        row.last_activity_height = std::max(row.last_activity_height,source.last_activity_height);
        row.signing_scripts.insert(source.signing_scripts.begin(),source.signing_scripts.end());

        auto& totals = row.rosettes;
        const auto& announced = source.rosettes;
        for (size_t tier=0;tier<totals.counts.size();++tier) {
            totals.complete[tier] = totals.complete[tier] && announced.complete[tier];
            if (totals.complete[tier]) AddProfileCounter(totals.counts[tier],announced.counts[tier]);
        }
        totals.largest_gap_complete = totals.largest_gap_complete && announced.largest_gap_complete;
        // For equal gaps, keep the highest available merit of a real record.
        if (std::pair{announced.largest_gap,announced.largest_gap_merit_hundredths}>
            std::pair{totals.largest_gap,totals.largest_gap_merit_hundredths}) {
            totals.largest_gap = announced.largest_gap;
            totals.largest_gap_merit_hundredths = announced.largest_gap_merit_hundredths;
            totals.largest_gap_merit_above_40 = announced.largest_gap_merit_above_40;
        }
    }
    for (auto& [id,row] : profiles) result.rows.push_back(std::move(row));
    std::sort(result.rows.begin(),result.rows.end(),[](const auto& a,const auto& b) {
        if (a.validated_search_positions!=b.validated_search_positions)
            return a.validated_search_positions>b.validated_search_positions;
        return a.operator_id.GetHex()<b.operator_id.GetHex();
    });
    return result;
}

} // namespace pgn::core
