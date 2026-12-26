#pragma once

#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>
#include <vector>

struct FrontierRunLaneState {
    std::string runId;
    std::string state;
    bool authoritative{false};
    bool stale{false};
    bool terminalSealed{false};
};

inline std::vector<std::string> FrontierCurrentRunIds(
    const std::vector<FrontierRunLaneState>& lanes)
{
    std::vector<std::string> runs;
    for (const FrontierRunLaneState& lane : lanes) {
        // CURRENT means the latest ON session represented by each physical
        // lane, not merely a process that happens to be alive this frame.  A
        // clean stop or a finite-band terminal record must therefore retain
        // its points until that lane starts a newer run.
        if (lane.runId.empty()) continue;
        if (std::find(runs.cbegin(), runs.cend(), lane.runId) == runs.cend()) {
            runs.push_back(lane.runId);
        }
    }
    return runs;
}

inline bool FrontierIncludeGapEvent(std::string_view runId,
                                    const std::vector<std::string>& activeRunIds,
                                    bool fullHistory,
                                    long long eventObservedUtcMs,
                                    long long uiSessionStartedUtcMs)
{
    if (fullHistory) return true;
    // CURRENT is deliberately session-local.  The reader bootstraps existing
    // JSONL/receipts at startup; even an old event carrying the still-active
    // run id belongs to FULL HISTORY until a newly observed event arrives.
    if (eventObservedUtcMs < uiSessionStartedUtcMs) return false;
    return std::find(activeRunIds.cbegin(), activeRunIds.cend(), runId) != activeRunIds.cend();
}
