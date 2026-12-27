// Copyright (c) 2026 The PGN developers. MIT.
// 36 confirmations instead of 100 before a mined coin is spent, from one median time on and never before.
#include <coins.h>
#include <consensus/tx_verify.h>
#include <consensus/validation.h>
#include <pgn/gold_chain_rules.h>
#include <primitives/transaction.h>

#include <cstdio>
#include <cstdlib>
#include <functional>
#include <limits>

const std::function<std::string(const char*)> G_TRANSLATION_FUN{nullptr};

namespace {
using namespace pgn::core;
void Need(bool holds, const char* what)
{
    if (holds) return;
    std::fprintf(stderr, "FAIL: %s\n", what);
    std::exit(1);
}
constexpr int64_t Origin{1800000000};
constexpr GoldChainRules Dated{[] {
    auto rules = ColourGoldRules;
    rules.short_maturity_from = Origin;
    return rules;
}()};

// What a block at `height`, on top of `parent_median_time`, says of a coin mined at block 1000.
bool Spends(const GoldChainRules& rules, int height, int64_t parent_median_time, bool mined = true)
{
    CCoinsViewCache coins{&CoinsViewEmpty::Get()};
    const COutPoint coin{Txid::FromUint256(uint256::ONE), 0};
    coins.AddCoin(coin, Coin{CTxOut{COIN, CScript() << OP_TRUE}, 1000, mined}, false);
    CMutableTransaction spend;
    spend.vin.emplace_back(coin);
    spend.vout.emplace_back(COIN, CScript() << OP_TRUE);
    TxValidationState state;
    CAmount fee{0};
    const bool good = Consensus::CheckTxInputs(CTransaction{spend}, state, coins, height, fee, false, CoinbaseMaturity(rules, parent_median_time));
    Need(good || state.GetRejectReason() == "bad-txns-premature-spend-of-coinbase", "Only the wait refuses this coin");
    return good;
}
} // namespace

int main()
{
    for (const auto& entry : GoldChainRuleTable)
        if (entry.rules.short_maturity_from <= 0)
            Need(CoinbaseMaturity(entry.rules, std::numeric_limits<int64_t>::max()) == 100, "A chain without the date waits 100 blocks for ever");
    Need(!Spends(Dated, 1099, Origin - 1) && Spends(Dated, 1100, Origin - 1), "100 blocks until the date");
    Need(!Spends(Dated, 1035, Origin) && Spends(Dated, 1036, Origin), "36 blocks from the date on, for older coins too");
    Need(!Spends(ColourGoldRules, 1036, 0) && Spends(ColourGoldRules, 1100, 0), "The live chain before any date");
    Need(Spends(Dated, 1001, Origin, false), "A payment received waits for nothing");
    std::puts("PASS coinbase maturity");
}
