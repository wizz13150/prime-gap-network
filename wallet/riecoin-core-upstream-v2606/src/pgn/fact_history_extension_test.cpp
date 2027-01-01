// Copyright (c) 2026 The PGN developers. MIT.
// Checking only the steps added to a trail gives the verdict of checking the whole trail, on right and on wrong steps.
#include <pgn/fact_history.h>

#include <cstdio>
#include <cstdlib>
#include <map>
#include <random>
#include <set>

using namespace pgn::core;
namespace {
std::mt19937_64 dice{20270101};
int checks{0}, accepted{0}, refused{0};
void Need(bool ok, const char* why)
{
    ++checks;
    if (!ok) { std::fprintf(stderr, "FAIL fact history extension: %s (check %d)\n", why, checks); std::exit(1); }
}
uint256 Id(uint64_t kind, uint64_t number)
{
    uint256 id;
    for (int i{0}; i < 8; ++i) { id.begin()[i] = number >> (8 * i); id.begin()[8 + i] = kind >> (8 * i); }
    return id;
}
using Facts = std::map<uint256, FactClaim>;
using Archive = std::map<uint256, FactCommit>;

// The net of a trail as it was composed, one whole commit for each step.
std::optional<FactCommit> StepByStep(const FactHistoryTrail& trail)
{
    std::optional<FactCommit> net;
    std::map<uint256, FactCommit> unique;
    try {
        for (const auto& step : trail.steps) {
            const auto applied = step.Applied();
            if (!applied) return {};
            const auto [it, inserted] = unique.emplace(step.forward.after.tip, step.forward);
            if (!inserted && it->second != step.forward) return {};
            net = net ? ComposeFactCommits(*net, *applied) : applied;
        }
    } catch (const std::logic_error&) { return {}; }
    return net;
}

// The check as it was made at each block: the whole trail, from its first step.
bool Whole(const FactHistoryTrail& trail, const FactCommit& net, const Archive& archive, const Facts& base)
{
    Need(StepByStep(trail) == trail.Net(), "the two nets disagree");
    try {
        if (!trail.ValidFor(net)) return false;
        std::map<uint256, FactCommit> earlier;
        for (const auto& step : trail.steps) {
            const auto known = archive.find(step.forward.after.tip);
            if (known != archive.end() && known->second != step.forward) return false;
            if (step.direction == FactDirection::Rewind && known == archive.end() && !earlier.contains(step.forward.after.tip)) return false;
            if (step.direction == FactDirection::Forward) earlier.emplace(step.forward.after.tip, step.forward);
        }
        CheckFactTrailValues(trail, [&](const uint256& key) { const auto at = base.find(key); return at == base.end() ? std::nullopt : std::optional{at->second}; });
        return true;
    } catch (const std::logic_error&) { return false; }
}
bool Added(const FactHistoryTrail& held, const FactCommit& held_net, const FactHistoryTrail& added, const FactCommit& net,
           const Archive& archive, const Facts& base)
{
    try {
        CheckFactTrailExtension(held, held_net, added, net,
            [&](const uint256& tip) { const auto at = archive.find(tip); return at == archive.end() ? std::nullopt : std::optional{at->second}; },
            [&](const uint256& key) { const auto at = base.find(key); return at == base.end() ? std::nullopt : std::optional{at->second}; });
        return true;
    } catch (const std::logic_error&) { return false; }
}
FactCommit Block(const FactHead& before, uint64_t number, const Facts& now)
{
    FactCommit block{before, {before.chain, Id(1, number)}, {}};
    std::set<uint256> keys;
    for (uint64_t n{dice() % 5}; n; --n) keys.insert(Id(2, dice() % 12 + 1));
    for (const auto& key : keys) {
        const auto at = now.find(key);
        const auto old = at == now.end() ? std::nullopt : std::optional{at->second};
        std::optional<FactClaim> next{FactClaim{Id(3, dice() % 3 + 1), block.after.tip}};
        if (old && dice() % 2) next.reset();
        block.changes.push_back({key, old, next});
    }
    return block;
}
void Apply(Facts& facts, const FactCommit& commit)
{
    for (const auto& c : commit.changes) { if (c.after) facts[c.fact] = *c.after; else facts.erase(c.fact); }
}
} // namespace

int main()
{
    for (int round{0}; round < 3000; ++round) {
        Facts base;
        for (int i{0}; i < 4; ++i) base[Id(2, dice() % 12 + 1)] = {Id(3, 1), Id(1, 1)};
        Facts now{base};
        Archive archive;
        FactHead head{Id(9, 1), Id(1, 1)};
        uint64_t number{2};
        // A block already archived, so that it can be rewound first.
        FactHistoryTrail held;
        std::vector<FactCommit> branch;
        const auto extend = [&](FactHistoryTrail& trail) {
            if (!branch.empty() && dice() % 4 == 0) {
                const auto undone = branch.back(); branch.pop_back();
                trail.steps.push_back({FactDirection::Rewind, undone});
                const auto back = *trail.steps.back().Applied();
                Apply(now, back); head = back.after;
                return;
            }
            const auto block = Block(head, number++, now);
            trail.steps.push_back({FactDirection::Forward, block});
            Apply(now, block); head = block.after; branch.push_back(block);
        };
        for (uint64_t n{dice() % 6 + 1}; n; --n) extend(held);
        const auto held_net = held.Net();
        if (!held_net || !held_net->before || !Whole(held, *held_net, archive, base)) continue; // Back at its start: nothing staged.
        for (int turn{0}; turn < 4; ++turn) {
            const auto saved = std::tuple{now, head, number, branch};
            FactHistoryTrail added;
            for (uint64_t n{dice() % 2 + 1}; n; --n) extend(added);
            auto archived = archive;
            auto net = *held_net;
            bool built{true};
            const int harm = dice() % 9;
            auto& step = added.steps.back();
            auto& changes = step.forward.changes;
            if (harm == 1 && !changes.empty()) changes.front().before = FactClaim{Id(3, 77), Id(1, 77)};
            if (harm == 2) step.forward.after.tip = held.steps.front().forward.after.tip;
            if (harm == 3) step.direction = step.direction == FactDirection::Forward ? FactDirection::Rewind : FactDirection::Forward;
            if (harm == 4) { auto other = step.forward; other.changes.clear(); archived[other.after.tip] = other; }
            if (harm == 5) step.forward.before->tip = Id(1, 999);
            if (harm == 6) archived[step.forward.after.tip] = step.forward;
            try {
                for (const auto& one : added.steps) {
                    const auto applied = one.Applied();
                    if (!applied) { built = false; break; }
                    net = ComposeFactCommits(net, *applied);
                }
            } catch (const std::logic_error&) { built = false; }
            if (harm == 7 && !net.changes.empty()) net.changes.pop_back();
            auto both = held;
            both.steps.insert(both.steps.end(), added.steps.begin(), added.steps.end());
            const bool whole = Whole(both, net, archived, base), part = Added(held, *held_net, added, net, archived, base);
            Need(whole == part, "the two checks disagree");
            if (!built) Need(!part, "a step that cannot be applied");
            if (!harm && net.before) Need(part, "a right step is refused");
            ++(part ? accepted : refused);
            std::tie(now, head, number, branch) = saved;
        }
    }
    Need(accepted > 2000 && refused > 2000, "both verdicts are tried");
    std::printf("PASS fact history extension: %d checks, %d accepted, %d refused\n", checks, accepted, refused);
}
