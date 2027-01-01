// Copyright (c) 2026 The PGN developers
// Distributed under the MIT software license, see the accompanying COPYING file.
#pragma once
#include <pgn/fact_chainstate.h>

#include <algorithm>

namespace pgn::core {
// Local storage history, NOT block authenticity or scientific admission.
enum class FactDirection : uint8_t { Forward = 1, Rewind = 2 };
struct FactHistoryStep {
    FactDirection direction{};
    FactCommit forward;
    bool Valid() const {
        return (direction == FactDirection::Forward || direction == FactDirection::Rewind) &&
            forward.Valid() && forward.before && !forward.IsIdentity();
    }
    std::optional<FactCommit> Applied() const {
        if (!Valid()) return {};
        return direction == FactDirection::Forward ? std::optional{forward}
            : InvertFactCommit(forward, forward.after);
    }
    bool operator==(const FactHistoryStep&) const = default;
    template <typename Stream> void Serialize(Stream& s) const {
        if (!Valid()) throw std::ios_base::failure("Invalid fact history step");
        s << uint8_t{1} << static_cast<uint8_t>(direction) << forward;
    }
    template <typename Stream> void Unserialize(Stream& s) {
        uint8_t version{}, code{}; FactHistoryStep next;
        s >> version >> code >> next.forward;
        if (code == 1) next.direction = FactDirection::Forward;
        else if (code == 2) next.direction = FactDirection::Rewind;
        if (version != 1 || !next.Valid()) throw std::ios_base::failure("Invalid fact history step");
        *this = std::move(next);
    }
};
struct FactHistoryTrail {
    std::vector<FactHistoryStep> steps;
    std::optional<FactCommit> Net() const {
        // ComposeFactCommits from step to step, on one map instead of one for each step.
        std::map<uint256, FactChange> net;
        std::map<uint256, const FactCommit*> unique;
        std::optional<FactHead> first, last;
        for (const auto& step : steps) {
            const auto applied = step.Applied();
            if (!applied) return {};
            const auto [known, added] = unique.emplace(step.forward.after.tip, &step.forward);
            if (!added && *known->second != step.forward) return {};
            if (!last) first = applied->before;
            else if (applied->before != last) return {};
            for (const auto& c : applied->changes) {
                const auto [it, inserted] = net.emplace(c.fact, c);
                if (inserted) continue;
                if (it->second.after != c.before) return {};
                it->second.after = c.after;
                if (it->second.before == it->second.after) net.erase(it);
            }
            last = applied->after;
            // Back on the first tip, nothing may have changed.
            if (first->tip == last->tip && (*first != *last || !net.empty())) return {};
        }
        if (!last) return {};
        FactCommit result{first, *last, {}};
        result.changes.reserve(net.size());
        for (const auto& [key, change] : net) result.changes.push_back(change);
        return result.Valid() ? std::optional{std::move(result)} : std::nullopt;
    }
    bool ValidFor(const FactCommit& net) const { return Net() == net; }
    bool operator==(const FactHistoryTrail&) const = default;
    template <typename Stream> void Serialize(Stream& s) const {
        if (!Net()) throw std::ios_base::failure("Invalid fact history trail");
        s << uint8_t{1} << steps;
    }
    template <typename Stream> void Unserialize(Stream& s) {
        uint8_t version{}; FactHistoryTrail next;
        s >> version >> next.steps;
        if (version != 1 || !next.Net()) throw std::ios_base::failure("Invalid fact history trail");
        *this = std::move(next);
    }
};

// Unlike a scalar budget, head/tip equality does not commit the whole key map.
// Check even keys whose mutations CANCEL in Net(), against the actual base.
// Lookup must expose the committed pre-transition claim, including on replay.
template <typename Lookup>
void CheckFactTrailValues(const FactHistoryTrail& trail, Lookup&& lookup)
{
    std::map<uint256, std::optional<FactClaim>> overlay;
    for (const auto& step : trail.steps) {
        const auto applied = step.Applied();
        if (!applied) throw std::logic_error("Invalid fact history application");
        for (const auto& c : applied->changes) {
            auto it = overlay.find(c.fact);
            if (it == overlay.end()) it = overlay.emplace(c.fact, lookup(c.fact)).first;
            if (it->second != c.before) throw std::logic_error("Fact history intermediate prior claim mismatch");
            it->second = c.after;
        }
    }
}
// The same checks as on the whole trail, when `held` has passed them and gives `held_net`: only the added steps are read.
// A node that catches up adds one step for each block, and the trail grows until the next write to the disk.
template <typename Forward, typename Lookup>
void CheckFactTrailExtension(const FactHistoryTrail& held, const FactCommit& held_net, const FactHistoryTrail& added,
                             const FactCommit& net, Forward&& archived, Lookup&& lookup)
{
    auto made = held_net;
    for (size_t i{0}; i < added.steps.size(); ++i) {
        const auto& step = added.steps[i];
        const auto applied = step.Applied();
        if (!applied) throw std::logic_error("Invalid fact history application");
        bool earlier{false};
        const auto compare = [&](const FactHistoryStep& before) {
            if (before.forward.after.tip != step.forward.after.tip) return;
            if (before.forward != step.forward) throw std::logic_error("Fact history/net mismatch");
            earlier = earlier || before.direction == FactDirection::Forward;
        };
        for (const auto& before : held.steps) compare(before);
        for (size_t j{0}; j < i; ++j) compare(added.steps[j]);
        const std::optional<FactCommit> known = archived(step.forward.after.tip);
        if (known && *known != step.forward) throw std::logic_error("Conflicting immutable fact forward");
        if (step.direction == FactDirection::Rewind && !known && !earlier)
            throw std::logic_error("Fact rewind requires an archived or earlier actual forward");
        made = ComposeFactCommits(made, *applied);
    }
    if (made != net) throw std::logic_error("Fact history/net mismatch");
    CheckFactTrailValues(added, [&](const uint256& key) -> std::optional<FactClaim> {
        const auto at = std::lower_bound(held_net.changes.begin(), held_net.changes.end(), key,
            [](const FactChange& change, const uint256& wanted) { return change.fact < wanted; });
        return at != held_net.changes.end() && at->fact == key ? at->after : lookup(key);
    });
}
} // namespace pgn::core
