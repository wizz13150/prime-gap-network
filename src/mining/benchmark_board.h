#pragma once
// Benchmark tab · the community comparison, kept locally (study of 9 Dec 2026, sections 3.2 to 3.5, plan step
// 8). Pure C++: no network, no Qt. Results arrive already checked for signature and shape (filter 1); here:
//   - one result per (miner key, machine fingerprint, workload): the most recent wins, judged by the anchor
//     block height then the signed date, never by arrival order; a signed withdrawal removes it and keeps a
//     marker, so an older copy arriving later does not come back;
//   - a lifetime of 180 days;
//   - filter 2: above the workload's physical ceiling, "implausible", out of the ranking;
//   - filter 3: per model with results from at least 5 distinct keys, a score more than 3.5 median absolute
//     deviations, or 25 %, above the model's median is "to check": listed last, out of the model's median and
//     of the ranking. Slow results are never set aside: a slow machine is real information;
//   - a model with fewer than 3 distinct keys says "few measurements";
//   - workloads (W1, W2...) never mix.
// Nothing is deleted for being odd: it is labelled, and its author sees why.

#include "mining/benchmark_score.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <vector>

namespace pgn::mining::bench {

inline constexpr std::int64_t LifetimeMs = std::int64_t(180) * 24 * 3600 * 1000;
inline constexpr int ModelMinimumKeys = 5;   // for filter 3
inline constexpr int FewKeys = 3;            // below: "few measurements"
inline constexpr double OutlierDeviations = 3.5;
inline constexpr double OutlierShare = 0.25;

struct BoardEntry {
    std::string owner, fingerprint, workload;  // the unique key
    std::int64_t anchorHeight = 0, createdMs = 0;
    std::string model;      // normalized "vendor model"
    double score = 0;
    bool currentEngine = true;
    bool battery = false, throttled = false, unstable = false;
};

enum class Standing { Ranked, Unranked, Implausible, ToCheck };

inline const char* standingName(Standing s)
{
    switch (s) {
    case Standing::Ranked: return "ranked";
    case Standing::Unranked: return "unranked";
    case Standing::Implausible: return "implausible";
    case Standing::ToCheck: return "to check";
    }
    return "";
}

struct ModelSummary {
    std::string workload, model;
    double median = 0;
    int machines = 0, keys = 0;
    bool fewMeasurements = true;
};

class Board {
public:
    explicit Board(std::map<std::string, double> ceilings = {}) : ceilings_(std::move(ceilings)) {}

    // A checked result; false when an equal or more recent one (or a withdrawal) is already kept.
    bool receive(const BoardEntry& e)
    {
        const auto key = std::make_tuple(e.owner, e.fingerprint, e.workload);
        const auto stamp = std::make_pair(e.anchorHeight, e.createdMs);
        if (auto w = withdrawn_.find(key); w != withdrawn_.end() && w->second >= stamp) return false;
        auto it = entries_.find(key);
        if (it != entries_.end() && std::make_pair(it->second.anchorHeight, it->second.createdMs) >= stamp) return false;
        entries_[key] = e;
        dirty_ = true;
        return true;
    }

    // A signed withdrawal for the same unique key; it removes any result signed before it.
    void withdraw(const std::string& owner, const std::string& fingerprint, const std::string& workload,
                  std::int64_t anchorHeight, std::int64_t createdMs)
    {
        const auto key = std::make_tuple(owner, fingerprint, workload);
        const auto stamp = std::make_pair(anchorHeight, createdMs);
        auto& marker = withdrawn_[key];
        marker = std::max(marker, stamp);
        auto it = entries_.find(key);
        if (it != entries_.end() && std::make_pair(it->second.anchorHeight, it->second.createdMs) <= stamp) {
            entries_.erase(it);
            dirty_ = true;
        }
    }

    void expire(std::int64_t nowMs)
    {
        for (auto it = entries_.begin(); it != entries_.end();)
            if (nowMs - it->second.createdMs > LifetimeMs) {
                it = entries_.erase(it);
                dirty_ = true;
            } else {
                ++it;
            }
    }

    std::size_t size() const { return entries_.size(); }

    Standing standing(const BoardEntry& e) const
    {
        refresh();
        const auto key = std::make_tuple(e.owner, e.fingerprint, e.workload);
        if (auto it = standings_.find(key); it != standings_.end()) return it->second;
        return Standing::Unranked;
    }

    std::vector<ModelSummary> models(const std::string& workload) const
    {
        refresh();
        std::vector<ModelSummary> out;
        for (const auto& [k, s] : summaries_)
            if (k.first == workload) out.push_back(s);
        return out;
    }

    // Share of ranked machines of this workload strictly slower than `score`, in percent (-1: nobody ranked).
    double rankPercent(const std::string& workload, double score) const
    {
        refresh();
        int slower = 0, all = 0;
        for (const auto& [key, e] : entries_) {
            if (e.workload != workload || standings_.at(key) != Standing::Ranked) continue;
            ++all;
            slower += e.score < score ? 1 : 0;
        }
        return all ? 100.0 * slower / all : -1;
    }

private:
    using Key = std::tuple<std::string, std::string, std::string>;
    std::map<std::string, double> ceilings_;  // workload -> physical ceiling of a score
    std::map<Key, BoardEntry> entries_;
    std::map<Key, std::pair<std::int64_t, std::int64_t>> withdrawn_;
    mutable bool dirty_ = true;
    mutable std::map<Key, Standing> standings_;
    mutable std::map<std::pair<std::string, std::string>, ModelSummary> summaries_;

    void refresh() const
    {
        if (!dirty_) return;
        standings_.clear();
        summaries_.clear();
        std::map<std::pair<std::string, std::string>, std::vector<const Key*>> byModel;
        for (const auto& [key, e] : entries_) {
            const auto c = ceilings_.find(e.workload);
            if (c != ceilings_.end() && e.score > c->second) {
                standings_[key] = Standing::Implausible;
                continue;
            }
            const bool rankable = e.currentEngine && !e.battery && !e.throttled && !e.unstable;
            standings_[key] = rankable ? Standing::Ranked : Standing::Unranked;
            byModel[{e.workload, e.model}].push_back(&key);
        }
        for (const auto& [model, keys] : byModel) {
            std::vector<double> scores;
            std::set<std::string> owners;
            for (const auto* key : keys) {
                scores.push_back(entries_.at(*key).score);
                owners.insert(std::get<0>(*key));
            }
            double mid = median(scores);
            if (int(owners.size()) >= ModelMinimumKeys) {
                const double mad = medianAbsoluteDeviation(scores);
                std::vector<double> kept;
                std::set<std::string> keptOwners;
                for (const auto* key : keys) {
                    const double s = entries_.at(*key).score;
                    if (s > mid + OutlierDeviations * mad || s > (1 + OutlierShare) * mid) {
                        standings_[*key] = Standing::ToCheck;
                    } else {
                        kept.push_back(s);
                        keptOwners.insert(std::get<0>(*key));
                    }
                }
                mid = median(kept);
                owners = keptOwners;
            }
            ModelSummary s;
            s.workload = model.first;
            s.model = model.second;
            s.median = mid;
            s.machines = int(keys.size());
            s.keys = int(owners.size());
            s.fewMeasurements = s.keys < FewKeys;
            summaries_[model] = s;
        }
        dirty_ = false;
    }
};

}  // namespace pgn::mining::bench
