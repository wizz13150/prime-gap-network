// R03/R04. Only the RPC transport, branch, physical indices and audit facts are fixtures.
#include <cstdint>
#include <iostream>
#include <limits>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <pgn/gold_chain_rules.h>

using pgn::core::GoldSelfDrawList;
#include "r03_frontier.inc"

struct NativeReportAudit {
    struct { uint64_t start; } range;
    bool audited;
    bool Audited() const { return audited; }
};
using NativeAuditLedger = std::vector<std::pair<uint64_t, NativeReportAudit>>;
bool NativeAuditOperatorsAllowed(const NativeAuditLedger&, const NativeReportAudit&) { return true; }
#include "r03_qualified.inc"

struct Tip { int nHeight; };
const NativeAuditLedger* ReadRpcAuditLedger(const NativeAuditLedger* ledger, int, const Tip&) { return ledger; }
bool GoldRangeClosedOnBranch(const std::set<uint64_t>& view, int, uint64_t n) { return view.count(n); }
struct Policy { int Definition() const { return 0; } };
// Inputs are already aligned physical indices, not arbitrary integer endpoints.
std::optional<uint64_t> GoldPhysicalRange(int, uint64_t n) { return n; }

struct UniValue {
    enum Type { VARR };
    explicit UniValue(Type) {}
    std::vector<std::string> entries;
    void push_back(std::string value) { entries.push_back(std::move(value)); }
};
struct Result {
    std::string mode{"absent"};
    void pushKV(std::string key, std::string value) {
        if (key != "self_draw_from") throw std::logic_error(key);
        mode = std::move(value);
    }
    void pushKV(std::string key, UniValue window) const {
        if (key != "self_reservation_window") throw std::logic_error(key);
        std::cout << mode << '\n';
        for (const auto& range : window.entries) std::cout << range << '\n';
    }
};

int main(int argc, char** argv)
{
    if (argc != 2) return 1;
    std::set<uint64_t> view;
    unsigned count;
    if (!(std::cin >> count)) return 2;
    for (unsigned i = 0; i < count; ++i) {
        uint64_t n;
        if (!(std::cin >> n)) return 3;
        view.insert(n);
    }
    int rows;
    if (!(std::cin >> rows)) return 4;
    NativeAuditLedger reports;
    for (int i = 0; i < rows; ++i) {
        uint64_t n;
        bool passed;
        if (!(std::cin >> n >> passed)) return 5;
        reports.emplace_back(n, NativeReportAudit{{n}, passed});
    }
    const auto* manager = rows < 0 ? nullptr : &reports;
    const int history = 0, chain = 0;
    const Tip tip{0};
    const Policy domain;
    const struct { const Policy* policy; } ranges{&domain};
    const struct { uint64_t first_range; } first{0};
    const auto* plan = &first;
    const auto& rules = pgn::core::WeeklyAuditGoldRules;
    GoldSelfFrontier state;
    state.closed = view.size();
    if (!view.empty()) state.top = *view.rbegin();
    const auto* frontier = &state;
    const bool wants_window = true;
    const std::optional<uint64_t> after_range;
    Result result;
    if (std::string{argv[1]} == "current") {
        #include "r03_window.inc"
    } else if (std::string{argv[1]} == "legacy") {
        // Core 1.0.23, parent of bef2645. native_compact_gold_rpc.inc blob eabc69569d35.
        if (wants_window) {
            UniValue window{UniValue::VARR};
            uint64_t free_ranges{0};
            for (auto range=GoldSelfDrawStart(plan->first_range,rules.self_window,*frontier);
                 free_ranges<rules.self_window && range<std::numeric_limits<uint64_t>::max(); ++range) {
                const bool closed=GoldRangeClosedOnBranch(view,chain,range);
                if (closed) continue;
                if (!GoldRangeInReach(plan->first_range,range,rules.self_reach,*frontier,closed)) break;
                ++free_ranges;
                if (!after_range || range>*after_range) window.push_back(std::to_string(range));
            }
            result.pushKV("self_reservation_window",std::move(window));
        }
    } else {
        return 6;
    }
}
