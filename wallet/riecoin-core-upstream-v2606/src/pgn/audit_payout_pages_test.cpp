// Copyright (c) 2026 The PGN developers. MIT.
#undef NDEBUG
#include <pgn/audit_payout_frontier.h>
#include <util/strencodings.h>
#include <util/translation.h>

#include <cassert>
#include <chrono>
#include <cstdio>
#include <iostream>
#include <string_view>
#include <utility>
#include <vector>

const TranslateFn G_TRANSLATION_FUN{nullptr};
namespace {
using namespace pgn::core::audit_payout_pages;
using Clock = std::chrono::steady_clock;
constexpr uint16_t PAGE_OUTPUTS{128};
constexpr CAmount AUDIT_POT{1'250'000'000'000};

CScript SampleRecipient(uint32_t id)
{
    std::vector<unsigned char> bytes(20);
    for (unsigned i = 0; i < 4; ++i) bytes[i] = static_cast<unsigned char>(id >> (i * 8));
    return CScript{} << OP_0 << bytes;
}

void ExerciseFrontier(const std::vector<std::vector<Node>>& tree, std::span<const CTxOut> all)
{
    const auto pages = (all.size() + PAGE_OUTPUTS - 1) / PAGE_OUTPUTS;
    const auto root = tree.back().front().hash;
    const auto group_size = pages >= 64 ? size_t{64} : size_t{2};
    size_t max_bytes{}, groups{};
    double verify_ms{};
    CAmount paid{};
    for (size_t first = 0; first < pages; first += group_size) {
        const auto last = std::min(pages, first + group_size);
        const auto offset = first * PAGE_OUTPUTS;
        const auto outputs = all.subspan(offset, std::min(all.size(), last * PAGE_OUTPUTS) - offset);
        std::vector<Node> siblings;
        const auto collect = [&](const auto& self, size_t level, size_t index) -> void {
            const auto low = index << level;
            const auto high = (index + 1) << level;
            if (high <= first || low >= last) {
                siblings.push_back(tree[level][index]);
            } else if (low < first || high > last) {
                self(self, level - 1, index * 2);
                self(self, level - 1, index * 2 + 1);
            }
        };
        collect(collect, tree.size() - 1, 0);

        DataStream proof;
        WriteCompactSize(proof, last - first);
        WriteCompactSize(proof, siblings.size());
        for (const auto& node : siblings) proof << node;
        max_bytes = std::max(max_bytes, proof.size());
        assert(proof.size() < MaximumAuthorizationBytes);
        auto wire = proof;
        wire << uint8_t{17}; // Scope approvals start immediately after the proof.
        const auto start = Clock::now();
        const auto accepted = ReadPaymentFrontier(wire, root, AUDIT_POT, all.size(), PAGE_OUTPUTS, offset, outputs);
        verify_ms += std::chrono::duration<double, std::milli>(Clock::now() - start).count();
        assert(accepted && accepted->outputs == outputs.size() && wire.size() == 1 && wire[0] == std::byte{17});
        paid += accepted->paid;

        if (first == 0 || last == pages) {
            std::vector<CTxOut> altered(outputs.begin(), outputs.end());
            ++altered.back().nValue;
            wire = proof;
            assert(!ReadPaymentFrontier(wire, root, AUDIT_POT, all.size(), PAGE_OUTPUTS, offset, altered));
            wire = proof;
            assert(!ReadPaymentFrontier(wire, root, AUDIT_POT, all.size(), PAGE_OUTPUTS, offset + PAGE_OUTPUTS, outputs));

            DataStream extra;
            WriteCompactSize(extra, last - first);
            WriteCompactSize(extra, siblings.size() + 1);
            for (const auto& node : siblings) extra << node;
            extra << Node{};
            assert(!ReadPaymentFrontier(extra, root, AUDIT_POT, all.size(), PAGE_OUTPUTS, offset, outputs));
        }
        ++groups;
    }
    assert(paid == AUDIT_POT);
    std::printf("{\"frontier_recipients\":%zu,\"groups\":%zu,\"largest_group_proof_bytes\":%zu,"
                "\"verify_ms\":%.3f,\"verified_atomic\":%lld}\n",
                all.size(), groups, max_bytes, verify_ms, static_cast<long long>(paid));
}

void ReadFrontierFixture(const uint256& root, std::span<const CTxOut> outputs)
{
    size_t offset{}, groups{};
    CAmount paid{};
    for (std::string line; std::cin >> line;) {
        assert(line.size() <= 2 * MaximumAuthorizationBytes && IsHex(line));
        DataStream proof(ParseHex(line));
        const auto checked = ReadPaymentFrontier(proof, root, AUDIT_POT, outputs.size(),
                                                PAGE_OUTPUTS, offset, outputs.subspan(offset));
        assert(checked && proof.empty());
        offset += checked->outputs;
        paid += checked->paid;
        ++groups;
    }
    assert(std::cin.eof() && offset == outputs.size() && paid == AUDIT_POT);
    std::printf("{\"cross_language_recipients\":%zu,\"groups\":%zu,\"verified_atomic\":%lld}\n",
                outputs.size(), groups, static_cast<long long>(paid));
}

void Exercise(uint32_t recipients, bool read_fixture = false)
{
    const auto started = Clock::now();
    std::vector<std::pair<uint256, CTxOut>> ordered;
    ordered.reserve(recipients);
    for (uint32_t i = 0; i < recipients; ++i) {
        auto script = SampleRecipient(i);
        const auto amount = AUDIT_POT / recipients + (i < AUDIT_POT % recipients ? 1 : 0);
        const auto key = RecipientKey(script);
        ordered.emplace_back(key, CTxOut{amount, std::move(script)});
    }
    std::sort(ordered.begin(), ordered.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<CTxOut> outputs;
    outputs.reserve(recipients);
    for (auto& item : ordered) outputs.push_back(std::move(item.second));
    const std::span<const CTxOut> all{outputs};
    const size_t pages = (recipients + PAGE_OUTPUTS - 1) / PAGE_OUTPUTS;
    std::vector<std::vector<Node>> tree{1, std::vector<Node>(std::bit_ceil(pages))};
    for (size_t i = 0; i < pages; ++i) {
        const auto offset = i * PAGE_OUTPUTS;
        auto leaf = MakeLeaf(offset, all.subspan(offset, std::min<size_t>(PAGE_OUTPUTS, recipients - offset)));
        assert(leaf);
        tree.front()[i] = std::move(*leaf);
    }
    while (tree.back().size() > 1) {
        const auto& nodes = tree.back();
        std::vector<Node> upper;
        for (size_t n = 0; n < nodes.size(); n += 2) {
            auto parent = MakeParent(nodes[n], nodes[n+1]);
            assert(parent);
            upper.push_back(std::move(*parent));
        }
        tree.push_back(std::move(upper));
    }
    const auto built = Clock::now();
    const auto& root = tree.back().front();
    assert(root.total == AUDIT_POT);
    if (read_fixture) {
        ReadFrontierFixture(root.hash, all);
        return;
    }
    CAmount paid{};
    size_t proof_bytes{};
    size_t largest_proof{};
    for (size_t page = 0; page < pages; ++page) {
        std::vector<Node> branch;
        for (size_t level = 0; level + 1 < tree.size(); ++level) branch.push_back(tree[level][(page >> level) ^ 1]);
        const auto offset = page * PAGE_OUTPUTS;
        const auto rows = all.subspan(offset, std::min<size_t>(PAGE_OUTPUTS, recipients - offset));
        const auto accepted = VerifyPage(root.hash, AUDIT_POT, recipients, PAGE_OUTPUTS, offset, rows, branch);
        assert(accepted && *accepted > 0 && *accepted <= AUDIT_POT - paid);
        paid += *accepted;
        const size_t bytes = branch.size() * GetSerializeSize(Node{});
        proof_bytes += bytes;
        largest_proof = std::max(largest_proof, bytes);
        if (page == 0) {
            auto changed = std::vector<CTxOut>(rows.begin(), rows.end());
            ++changed[0].nValue;
            assert(!VerifyPage(root.hash, AUDIT_POT, recipients, PAGE_OUTPUTS, offset, changed, branch));
            assert(!VerifyPage(root.hash, AUDIT_POT + 1, recipients, PAGE_OUTPUTS, offset, rows, branch));
            if (pages > 1) {
                assert(!VerifyPage(root.hash, AUDIT_POT, recipients, PAGE_OUTPUTS, PAGE_OUTPUTS, rows, branch));
                auto invalid_branch = branch;
                ++invalid_branch.front().total;
                assert(!VerifyPage(root.hash, AUDIT_POT, recipients, PAGE_OUTPUTS, offset, rows, invalid_branch));
                auto duplicate = tree.front()[1];
                duplicate.first_recipient = tree.front()[0].last_recipient;
                assert(!MakeParent(tree.front()[0], duplicate));
            }
        }
    }
    assert(paid == AUDIT_POT);
    if (recipients == 129 || recipients == 1000) {
        const size_t first_page = recipients == 129 ? 0 : 1;
        const size_t offset = first_page * PAGE_OUTPUTS;
        const auto rows = all.subspan(offset, std::min<size_t>(2 * PAGE_OUTPUTS, recipients - offset));
        const auto append_page = [&](DataStream& wire, size_t page) {
            WriteCompactSize(wire, std::min<size_t>(PAGE_OUTPUTS, recipients - page * PAGE_OUTPUTS));
            for (size_t i = 0; i + 1 < tree.size(); ++i) wire << tree[i][(page >> i) ^ 1];
        };
        DataStream wire;
        WriteCompactSize(wire, 2);
        append_page(wire, first_page);
        append_page(wire, first_page + 1);
        const auto valid = wire;
        // At the opening, approvals follow the pages. The reader must
        // consume exactly the page bytes and leave those signatures intact.
        wire << uint8_t{17};
        const auto joined = ReadPaymentPages(wire, root.hash, AUDIT_POT, recipients, PAGE_OUTPUTS, offset, rows);
        CAmount sum{};
        for (const auto& row : rows) sum += row.nValue;
        assert(joined && joined->outputs == rows.size() && joined->paid == sum);
        assert(wire.size() == 1 && wire[0] == std::byte{17});

        DataStream repeated;
        WriteCompactSize(repeated, 2);
        append_page(repeated, first_page);
        append_page(repeated, first_page);
        assert(!ReadPaymentPages(repeated, root.hash, AUDIT_POT, recipients, PAGE_OUTPUTS, offset, rows));

        auto altered = std::vector<CTxOut>(rows.begin(), rows.end());
        ++altered[PAGE_OUTPUTS].nValue;
        auto replay = valid;
        assert(!ReadPaymentPages(replay, root.hash, AUDIT_POT, recipients, PAGE_OUTPUTS, offset, altered));
        replay = valid;
        assert(!ReadPaymentPages(replay, root.hash, AUDIT_POT, recipients, PAGE_OUTPUTS, offset, rows.first(PAGE_OUTPUTS)));
        replay = valid;
        assert(!ReadPaymentPages(replay, root.hash, AUDIT_POT, recipients, PAGE_OUTPUTS, offset + PAGE_OUTPUTS, rows));
    }
    const auto ended = Clock::now();
    const double build_ms = std::chrono::duration<double, std::milli>(built - started).count();
    const double replay_ms = std::chrono::duration<double, std::milli>(ended - built).count();
    std::printf("{\"recipients\":%u,\"pages\":%zu,\"total_proof_bytes\":%zu,\"largest_proof_bytes\":%zu,"
                "\"output_bytes\":%zu,\"build_ms\":%.3f,\"replay_and_controls_ms\":%.3f,\"root\":\"%s\"}\n",
                recipients, pages, proof_bytes, largest_proof, recipients * GetSerializeSize(outputs.front()),
                build_ms, replay_ms, root.hash.GetHex().c_str());
    std::fflush(stdout);
    ExerciseFrontier(tree, all);
}
} // namespace

int main(int argc, char** argv)
{
    if (argc == 2 && std::string_view(argv[1]) == "--frontier-from-stdin") {
        Exercise(100000, true);
        return 0;
    }
    if (argc != 1) return 2;
    const auto payout = *uint256::FromHex("a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1a1");
    const auto credits = *uint256::FromHex("b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2b2");
    const auto approval = OpeningCommitment(10, 129, payout, AUDIT_POT, 131, credits);
    assert(approval.GetHex() == "340485317cce2c1f1e5a74b020b3613f11f4806ffd4f0960d2a9189229a97753");
    assert(approval != OpeningCommitment(10, 129, payout, AUDIT_POT, 130, credits));
    for (auto recipients : {2, 129, 1000, 10000, 100000}) Exercise(recipients);
}
