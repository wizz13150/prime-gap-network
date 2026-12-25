// MIT. Canonical report inclusion with public BIP322 fixtures, offline.
#include <pgn/native_autonomous_admission.h>
#include <pgn/native_test_bip322.h>
#include <consensus/consensus.h>
#include <util/strencodings.h>
#include <util/translation.h>

#include <chrono>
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

    GoldClaim Report(uint8_t index, const Hash& count_root = PublicRoot) const
    {
        GoldClaim report{};
        report.request.begin()[0] = index;
        report.request.begin()[31] = static_cast<uint8_t>(255 - index);
        report.range = index;
        report.owner = owner;
        report.proof.count_root = count_root;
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

    bool Check(const CMutableTransaction& candidate, bool payable_gaps = false) const
    {
        const CTransaction coinbase{candidate};
        const auto winner = ReadGoldClaim(coinbase, Limits);
        const auto batch = ReadReportBatchRoot(coinbase);
        if (!winner || !batch || !VerifyReportCommitment(winner->proof,
                {ToHash(chain), ToHash(winner->request)}, *batch, parent, owner, Limits.scripts, true)) return false;
        return VerifyAutonomousDeposits(coinbase, chain, *winner, *batch, Limits, payable_gaps, [&](const AutonomousDeposit& deposit) {
            const auto& report = deposit.report;
            return VerifyGoldSelfReservation(chain, WeeklyAuditGoldRules, report.request, report.range,
                                             report.owner, *report.lease, Limits.scripts);
        });
    }
};

CTxOut Deposit(const GoldClaim& report, const Points& points, const Bytes& gaps = {})
{
    DataStream payload;
    payload << BuildGoldClaimScript(report, Limits).value();
    for (const auto& point : points) payload << point;
    for (const uint8_t byte : gaps) payload << byte;
    const auto* begin = reinterpret_cast<const uint8_t*>(payload.data());
    const auto tag = gaps.empty() ? AutonomousDepositTag : PayableGapsDepositTag;
    return CTxOut{0, CScript{} << OP_RETURN << Bytes{tag.begin(), tag.end()}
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
    need(!ReadAutonomousDeposit(Deposit(invalid, wrong), Limits, false), "Invalid point accepted under its own root");
    invalid = second;
    invalid.lease->deadline++;
    changed.vout[3] = Deposit(invalid, f.points);
    need(!f.Check(changed), "Changed ticket assignment accepted");
    need(AutonomousTicketDepositKey(f.chain, invalid) == AutonomousTicketDepositKey(f.chain, second) &&
         AutonomousDepositBinding(invalid) != AutonomousDepositBinding(second), "Ticket binding lost its assignment");
    invalid = second;
    invalid.lease->epoch->ordinal++;
    need(!ReadAutonomousDeposit(Deposit(invalid, f.points), Limits, false), "Different reservation ordinal accepted");
    invalid.lease->epoch.reset();
    need(!ReadAutonomousDeposit(Deposit(invalid, f.points), Limits, false), "Missing self reservation epoch accepted");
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

// The ten gaps paid on testnet ticket 11662 (block 879, 23 Dec 2026): offset of the lower prime, and gap.
constexpr std::array<std::pair<uint64_t, unsigned>, 10> RealGaps{{
    {50833558143907, 1184}, {114239601390109, 1220}, {115675212373071, 1306}, {161710821303153, 1146},
    {166870217232693, 1216}, {168795945508041, 1188}, {171148507121971, 1152}, {189444739505863, 1218},
    {198783864945463, 1148}, {211159033273893, 1158}}};
// The same bytes, leaf and root as tests/test_payable_gaps.py.
const auto RealWire = ParseHex("0aa3032d9c3b2e0050021d32dc7ae6670062024f5cf1bb3469008d0271630f3c1393003d0235910580c497006002c91c5fde8499"
                               "0052023389f89da89b004002c71e678a4cac006102373ba8f9cab4003e02255e2b4b0cc0004302");
const auto GapsRoot = Raw("5e7d0e0580c8c4aaeeb8bbca5940d1088bdc22bf4723eb48c48518da16a4156b");

void CheckPayableGaps()
{
    const Integer start = Integer{150915250000ULL} * 1000000000ULL, width = 250000000000000ULL;
    PayableGaps gaps;
    for (const auto& [offset, gap] : RealGaps) gaps.push_back({offset, static_cast<uint16_t>(gap / 2)});
    need(EncodePayableGaps(gaps) == RealWire, "The list differs from the one of the engine");
    need(DecodePayableGaps(RealWire) == gaps, "The list is not read back");
    need(PayableGapsLeaf(RealWire) == Raw("c71c33c58ac21d2a2668b5da1d0fc82fa2047a9aa12400fa59dbdf9f5834756b"),
         "The leaf differs from the one of the engine");
    need(EncodePayableGaps({}) == Bytes{0} && DecodePayableGaps(Bytes{0})->empty(), "A ticket without a gap lost its list");
    auto wire = RealWire;
    wire.push_back(0);
    need(!DecodePayableGaps(wire) && !DecodePayableGaps({}), "Wrong length accepted");
    wire = RealWire;
    std::swap_ranges(wire.begin() + 1, wire.begin() + 10, wire.begin() + 10);
    need(!DecodePayableGaps(wire), "Unsorted list accepted");
    wire = RealWire;
    std::copy_n(wire.begin() + 1, 9, wire.begin() + 10);
    need(!DecodePayableGaps(wire), "Repeated gap accepted");
    wire = Bytes(1 + 101 * PayableGapBytes);
    wire[0] = 101;
    need(!DecodePayableGaps(wire) && !EncodePayableGaps(PayableGaps(101, {1, 1})), "Oversized list accepted");

    const auto begin = std::chrono::steady_clock::now();
    need(VerifyPayableGaps(gaps, start, width), "Ten real gaps were refused");
    std::cout << "ten real gaps found again in " << std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - begin).count() << " ms\n";
    need(!VerifyPayableGaps(gaps, start + 2, width), "Gaps of another place accepted");
    need(!VerifyPayableGaps(gaps, start, Integer{211159033273893ULL}), "A gap past the end of its ticket accepted");
    for (size_t i = 0; i < gaps.size(); ++i) {
        for (const int by : {-1, 1}) {
            auto wrong = gaps;
            wrong[i].half += by;
            need(!VerifyPayableGaps(wrong, start, width), "A gap between two numbers, one of them composite, accepted");
        }
        // Up to the prime after: both ends are primes, one more stands between them.
        auto wrong = gaps;
        const Integer lower = start + gaps[i].offset;
        do ++wrong[i].half;
        while (deterministicPrimeBelowMr12Bound(lower + 2 * wrong[i].half) != PrimeVerdict::Prime);
        need(!VerifyPayableGaps(wrong, start, width), "A gap over a prime accepted");
        const auto check = verifyConsecutiveGap(lower, 2 * wrong[i].half, 100000);
        need(check.verdict == GapVerdict::Invalid && check.interior_positions_checked == 2 * gaps[i].half,
             "The prime inside a false gap was not found where it is");
    }
    // The sieve and the plain search give one answer, on small numbers and on those of a ticket.
    for (const Integer& from : {Integer{2}, Integer{1900}, start}) {
        Integer lower = from;
        while (deterministicPrimeBelowMr12Bound(lower) != PrimeVerdict::Prime) ++lower;
        for (int seen = 0; seen < 200; ++seen) {
            Integer upper = lower + 1;
            while (deterministicPrimeBelowMr12Bound(upper) != PrimeVerdict::Prime) ++upper;
            for (Integer gap = 1; gap <= upper - lower + 8; ++gap)
                need((verifyConsecutiveGap(lower, gap, 100000).verdict == GapVerdict::Verified) == (lower + gap == upper),
                     "The sieve and the plain search differ");
            lower = upper;
        }
    }

    const Fixture f;
    auto report = f.Report(1, GapsRoot);
    const auto deposit = Deposit(report, f.points, RealWire);
    const auto read = ReadAutonomousDeposit(deposit, Limits, true);
    need(read && read->gaps == gaps, "A signed list was refused");
    need(!ReadAutonomousDeposit(deposit, Limits, false) && !IsAutonomousDeposit(deposit.scriptPubKey, false) &&
         IsAutonomousDeposit(deposit.scriptPubKey, true), "Before the rule the new mark means nothing");
    auto fewer = gaps;
    fewer.pop_back();
    need(!ReadAutonomousDeposit(Deposit(report, f.points, *EncodePayableGaps(fewer)), Limits, true),
         "A list the owner did not sign accepted");
    need(!ReadAutonomousDeposit(Deposit(report, f.points), Limits, true), "A signed list was dropped");
    const auto old = ReadAutonomousDeposit(Deposit(f.Report(1), f.points), Limits, true);
    need(old && !old->gaps, "A deposit from before the rule was refused");

    RangePoolDefinition pool{start - width, width, 1000, 0, 0};
    auto rules = ColourGoldRules;
    need(rules.payable_gaps_from == 0 && !PayableGapsKnown(rules, 1798999999), "The rule is not switched off");
    need(PayableGapsAdmitted(rules, pool, *old) && !PayableGapsAdmitted(rules, pool, *read), "A list without its rule");
    rules.payable_gaps_from = ReservationIssued(report.lease->deadline, TwoHoursFrom551f12d3);
    need(PayableGapsAdmitted(rules, pool, *read) && !PayableGapsAdmitted(rules, pool, *old), "The rule asks for the list");
    ++rules.payable_gaps_from;
    need(PayableGapsAdmitted(rules, pool, *old) && !PayableGapsAdmitted(rules, pool, *read), "Too early for the list");
    --rules.payable_gaps_from;
    pool.origin -= 2;
    need(!PayableGapsAdmitted(rules, pool, *read), "Gaps outside their ticket admitted");
    need(!PayableGapsKnown(rules, rules.payable_gaps_from - 7201) && PayableGapsKnown(rules, rules.payable_gaps_from - 7200),
         "The mark is read two hours early");
}
} // namespace
} // namespace pgn::core::compact_gold_audit

int main()
{
    ECC_Context ecc;
    pgn::core::compact_gold_audit::CheckInclusion();
    pgn::core::compact_gold_audit::CheckPayableGaps();
    std::cout << "PASS: autonomous Gold and batch deposits, assignment, roots, canonical order and payable gaps.\n";
}
