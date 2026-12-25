// MIT. Canonical report inclusion with public BIP322 fixtures, offline.
#include <pgn/native_autonomous_deposits.h>
#include <pgn/native_test_bip322.h>
#include <consensus/consensus.h>
#include <util/strencodings.h>
#include <util/translation.h>

#include <iostream>

extern const TranslateFn G_TRANSLATION_FUN = [](const char* text) { return std::string(text); };

namespace pgn::core::compact_gold_audit {
namespace {
using test::need;
constexpr WireBudget Limits{MAX_BLOCK_WEIGHT / WITNESS_SCALE_FACTOR, 3, {512, 10000}};
using Points = std::array<Hash, PartitionCount>;

Hash Raw(const char* hex)
{
    const auto bytes = ParseHex(hex);
    Hash result;
    need(bytes.size() == result.size(), "Expected a 32-byte fixture");
    std::ranges::copy(bytes, result.begin());
    return result;
}

// Independent SHA256 vectors for _public_nodes and ReportBatch(owned=True).
// The centiles alternate x(G), x(2G). Request IDs are in reverse display order.
const auto PublicRoot = Raw("d8b1a88b094afd11052edbe7caaeec1d6dc9df864b1c1314c041770b1df6bb8f");
const auto SingleRoot = Raw("60bb117007c2a823a4fc33166acaa7de1dfe4b4b1a9c9508e8f040b4a6f534bb");
const auto BatchRoot = Raw("ce2f4642b23c27b5608163312df5fb9a4caaf9ac5eb04d3981828aebc894b2f8");

struct Fixture {
    CKey signer{test::known(1)};
    CScript owner{GetScriptForDestination(WitnessV0KeyHash(signer.GetPubKey()))};
    uint256 chain, parent;
    Points points;

    Fixture()
    {
        std::fill(chain.begin(), chain.end(), 0x31);
        std::fill(parent.begin(), parent.end(), 0x72);
        const XOnlyPubKey first{signer.GetPubKey()}, second{test::known(2).GetPubKey()};
        for (size_t i = 0; i < points.size(); ++i)
            std::ranges::copy(i % 2 ? second : first, points[i].begin());
    }

    Bytes Sign(const ScriptWorkContext& context) const
    {
        const auto challenge = ScriptWorkChallenge(context, owner, Limits.scripts);
        need(challenge.has_value(), "Expected a native script challenge");
        return test::sign(*challenge, signer);
    }

    Bytes Signature(const GoldClaim& report, const uint256& anchor) const
    {
        const auto id = ReportIdentity({ToHash(chain), ToHash(report.request)},
                                       report.proof.count_root, report.proof.scientific_root);
        return Sign({chain, uint256{id}, anchor});
    }

    GoldClaim Report(uint8_t index) const
    {
        GoldClaim report{};
        report.request.begin()[0] = index;
        report.request.begin()[31] = static_cast<uint8_t>(255 - index);
        report.range = index;
        report.owner = owner;
        report.proof.count_root = PublicRoot;
        report.proof.scientific_root.fill(static_cast<uint8_t>(128 + index));
        report.proof.owner_signature = Signature(report, report.request);
        auto& lease = report.lease.emplace();
        lease.issuer = owner;
        lease.deadline = 1796447577;
        lease.generation[0] = index;
        lease.epoch = GoldLeaseEpochReference{GoldSelfReservationIdentity(chain), report.range};
        const GoldTicketAssignment ticket{report.request, report.range, lease.deadline, owner, owner, lease.generation};
        lease.signature = Sign(GoldTicketAssignmentContext(chain, lease.epoch->identity, ticket));
        return report;
    }

    bool Check(const CMutableTransaction& candidate) const
    {
        const CTransaction coinbase{candidate};
        const auto winner = ReadGoldClaim(coinbase, Limits);
        const auto batch = ReadReportBatchRoot(coinbase);
        if (!winner || !batch || !VerifyReportCommitment(winner->proof,
                {ToHash(chain), ToHash(winner->request)}, *batch, parent, owner, Limits.scripts, true)) return false;
        return VerifyAutonomousDeposits(coinbase, chain, *winner, *batch, Limits, [&](const GoldClaim& report) {
            return VerifyGoldSelfReservation(chain, WeeklyAuditGoldRules, report.request, report.range,
                                             report.owner, *report.lease, Limits.scripts);
        });
    }
};

CTxOut Deposit(const GoldClaim& report, const Points& points)
{
    DataStream payload;
    payload << BuildGoldClaimScript(report, Limits).value();
    for (const auto& point : points) payload << point;
    const auto* begin = reinterpret_cast<const uint8_t*>(payload.data());
    return CTxOut{0, CScript{} << OP_RETURN << Bytes{AutonomousDepositTag.begin(), AutonomousDepositTag.end()}
                               << Bytes{begin, begin + payload.size()}};
}

void CheckInclusion()
{
    const Fixture f;
    auto first = f.Report(1), second = f.Report(2), third = f.Report(3);
    CMutableTransaction cb;
    cb.vin.resize(1);
    cb.vin.front().prevout.SetNull();
    auto winner = first;
    winner.proof.owner_signature = f.Signature(winner, f.parent);
    cb.vout.emplace_back(0, BuildGoldClaimScript(winner, Limits).value());
    cb.vout.emplace_back(0, BuildReportBatchRootScript(SingleRoot));
    need(!f.Check(cb), "Missing Gold deposit accepted");
    cb.vout.push_back(Deposit(first, f.points));
    need(f.Check(cb), "Single Gold with the original report was refused");
    cb.vout.back() = Deposit(winner, f.points);
    need(!f.Check(cb), "Parent signature replaced the report signature");

    winner = third;
    winner.proof.report_index = 2;
    winner.proof.report_path = {
        Raw("7b5018c8e2981831655103ab319f0eaa7fbf26870098221852ef58f40f765154"),
        Raw("13d5f1b87affad08a76166c6ea3ff7776737f60e62d92b0eb29ddf0aff1765b7")};
    winner.proof.owner_signature = f.Signature(winner, f.parent);
    cb.vout = {CTxOut{0, BuildGoldClaimScript(winner, Limits).value()},
               CTxOut{0, BuildReportBatchRootScript(BatchRoot)},
               Deposit(first, f.points), Deposit(second, f.points), Deposit(third, f.points)};
    need(f.Check(cb), "Three reports with batch padding were refused");
    auto changed = cb;
    changed.vout.erase(changed.vout.begin() + 3);
    need(!f.Check(changed), "Missing batch ticket accepted");
    changed = cb;
    std::swap(changed.vout[2], changed.vout[3]);
    need(!f.Check(changed), "Unsorted batch accepted");
    changed.vout[2] = cb.vout[2];
    need(!f.Check(changed), "Repeated request accepted");
    changed = cb;
    changed.vout[3].nValue = 1;
    need(!f.Check(changed), "Nonzero deposit accepted");
    changed.vout[3] = cb.vout[3];
    changed.vout[3].scriptPubKey.pop_back();
    need(!f.Check(changed), "Short deposit accepted");
    changed = cb;
    auto& script = changed.vout[3].scriptPubKey;
    script.insert(script.begin() + 1, OP_PUSHDATA1);
    need(!f.Check(changed), "Noncanonical deposit tag accepted");
    auto invalid = second;
    invalid.proof.owner_signature.back() ^= 1;
    changed.vout[3] = Deposit(invalid, f.points);
    need(!f.Check(changed), "Invalid ticket owner signature accepted");
    auto wrong = f.points;
    wrong.back() = wrong.front();
    changed.vout[3] = Deposit(second, wrong);
    need(!f.Check(changed), "Different valid point accepted under the same root");
    wrong.back().fill(0xff);
    invalid = second;
    invalid.proof.count_root = Raw("28e845a6636a8d2e6f1091bb1fbc2cada8522aa01f608ca6406b459cef537d8f");
    need(!ReadAutonomousDeposit(Deposit(invalid, wrong), Limits), "Invalid point accepted under its own root");
    invalid = second;
    invalid.lease->deadline++;
    changed.vout[3] = Deposit(invalid, f.points);
    need(!f.Check(changed), "Changed ticket assignment accepted");
    need(AutonomousTicketDepositKey(f.chain, invalid) == AutonomousTicketDepositKey(f.chain, second) &&
         AutonomousDepositBinding(invalid) != AutonomousDepositBinding(second), "Ticket binding lost its assignment");
    invalid = second;
    invalid.lease->epoch->ordinal++;
    need(!ReadAutonomousDeposit(Deposit(invalid, f.points), Limits), "Different reservation ordinal accepted");
    invalid.lease->epoch.reset();
    need(!ReadAutonomousDeposit(Deposit(invalid, f.points), Limits), "Missing self reservation epoch accepted");
    auto large = second;
    large.proof.owner_signature.resize(AutonomousSignatureBytes);
    large.lease->signature.resize(750);
    need(FitsAutonomousClaim(large, Limits), "Expected a bounded unplaced claim");
    large.proof.report_path.resize(MaximumReportPath);
    need(!FitsAutonomousClaim(large, Limits), "Oversized placed claim accepted");
    const auto binding = AutonomousDepositBinding(third);
    third.proof.report_index = winner.proof.report_index;
    third.proof.report_path = winner.proof.report_path;
    need(AutonomousDepositBinding(third) == binding, "Batch path changed the binding");
    changed = cb;
    changed.vout[4] = Deposit(third, f.points);
    need(!f.Check(changed), "A deposit must precede placement in the batch");
}
} // namespace
} // namespace pgn::core::compact_gold_audit

int main()
{
    ECC_Context ecc;
    pgn::core::compact_gold_audit::CheckInclusion();
    std::cout << "PASS: autonomous Gold and batch deposits, assignment, roots and canonical order.\n";
}
