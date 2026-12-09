// Jumping champions: the singular series, the predicted champions and their transitions, and the exact sieve
// against known counts (pi(10^6) = 78498, 8169 twin pairs below 10^6, pi(2 * 10^6) = 148933).
#include "science/jumping_champions.h"
#include "science/jumping_champions_json.h"

#include <QFile>
#include <QJsonDocument>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

using namespace pgn::science;
namespace ch = pgn::science::champions;

static int checks = 0;
static void need(bool ok, const char* what)
{
    if (!ok) {
        std::printf("FAIL jumping champions: %s (after %d checks)\n", what, checks);
        std::exit(1);
    }
    ++checks;
}

static bool near(double a, double b, double tolerance) { return std::abs(a - b) <= tolerance; }

static const ch::Checkpoint* at(const ch::Result& r, double x)
{
    for (const auto& c : r.checkpoints)
        if (c.x == x) return &c;
    return nullptr;
}

int main(int argc, char** argv)
{
    // The singular series.
    const double s2 = 2 * ch::TwinConstant;
    need(near(ch::singular(2), s2, 1e-12) && near(ch::singular(4), s2, 1e-12) && near(ch::singular(8), s2, 1e-12), "S(2) = S(4) = S(8) = 2 C2");
    need(near(ch::singular(6), 2 * s2, 1e-12) && near(ch::singular(12), 2 * s2, 1e-12), "S(6) = 2 S(2)");
    need(near(ch::singular(30) / ch::singular(6), 4.0 / 3, 1e-12) && near(ch::singular(210) / ch::singular(30), 1.2, 1e-12), "primorial steps");
    need(near(ch::singular(2310) / ch::singular(210), 10.0 / 9, 1e-12) && near(ch::singular(14) / s2, 1.2, 1e-12), "S(2310), S(14)");
    need(ch::singular(0) == 0 && ch::singular(7) == 0 && ch::singular(-6) == 0, "no odd or empty gap");

    // Predicted champions and where they change.
    need(ch::predictedChampion(4) == 2 && ch::predictedChampion(10) == 6 && ch::predictedChampion(46) == 6, "2, then 6");
    need(ch::predictedChampion(100) == 30 && ch::predictedChampion(2000) == 210 && ch::predictedChampion(30000) == 2310, "30, 210, 2310");
    const auto t = ch::transitions();
    need(t.size() == 4, "four changes up to ln x = 50000");
    need(t[0].from == 2 && t[0].to == 6 && near(t[0].lnX, 4 / std::log(2.0), 1e-9), "2 -> 6 at ln x = 4 / ln 2");
    need(t[1].from == 6 && t[1].to == 30 && near(t[1].lnX, 24 / std::log(4.0 / 3), 1e-9), "6 -> 30 at ln x = 24 / ln(4/3)");
    need(t[2].from == 30 && t[2].to == 210 && near(t[2].lnX, 180 / std::log(1.2), 1e-9), "30 -> 210");
    need(t[3].from == 210 && t[3].to == 2310 && near(t[3].lnX, 2100 / std::log(10.0 / 9), 1e-6), "210 -> 2310");

    // The prediction itself: positive, growing with x, smaller for longer gaps of the same S(d).
    need(ch::predictedCount(6, 1e6) > ch::predictedCount(6, 1e5) && ch::predictedCount(2, 1e6) > ch::predictedCount(4, 1e6), "prediction shape");
    need(ch::predictedCount(6, 2) == 0 && ch::predictedCount(0, 1e6) == 0, "prediction edges");

    // Limits.
    need(!ch::analyse(10).error.isEmpty() && !ch::analyse(ch::MaxLimit + 1).error.isEmpty(), "limits refused");
    need(ch::heights(1000).front() == 100 && ch::heights(1000).back() == 1000, "heights");

    // The exact sieve.
    const auto r = ch::analyse(2'000'000, std::log(1e20));
    need(r.error.isEmpty() && r.primes == 148933, "pi(2 000 000) = 148933");
    const auto* m = at(r, 1e6);
    need(m && m->primes == 78498 && m->counts[0] == 8169, "pi(10^6) = 78498 and 8169 twin pairs");
    const auto* h = at(r, 100);
    need(h && h->primes == 25 && h->counts[0] == 8 && h->counts[1] == 7 && h->counts[2] == 7 && h->counts[3] == 1, "the gaps up to 100");
    need(h->champions.size() == 1 && h->champions[0] == 2, "2 is the champion up to 100");
    const auto& last = r.checkpoints.back();
    need(last.x == 2e6 && last.champions.size() == 1 && last.champions[0] == 6, "6 is the champion at 2 000 000");
    std::uint64_t all = r.longer;
    for (const auto n : last.counts) all += n;
    need(all == r.primes - 2, "every gap between odd primes is counted once");
    const double ratio6 = double(last.counts[2]) / last.predicted[2], ratio2 = double(last.counts[0]) / last.predicted[0];
    std::printf("primes %llu  champion %d  N(6) %llu predicted %.0f (x%.3f)  N(2) %llu predicted %.0f (x%.3f)  checkpoints %zu  longer %llu\n",
                (unsigned long long)r.primes, last.champions[0], (unsigned long long)last.counts[2], last.predicted[2], ratio6,
                (unsigned long long)last.counts[0], last.predicted[0], ratio2, r.checkpoints.size(), (unsigned long long)r.longer);
    // At this height the first-order prediction counts too few gaps (lower-order terms, not chance): about 31 % for
    // 6 and 17 % for 2. The view says so and gives no sigma against it.
    need(ratio6 > 1.15 && ratio6 < 1.45 && ratio2 > 1.05 && ratio2 < 1.3 && ratio6 > ratio2, "Hardy-Littlewood undercounts at 2 000 000, by known amounts");
    need(near(r.yourLnX, std::log(1e20), 1e-12) && r.yourChampion == 6, "your height: 6 is still the champion");

    // The packet.
    const auto packet = championsPacket(2'000'000, std::log(1e20));
    if (argc == 3 && std::string(argv[1]) == "--json") {  // for looking at the page with real counts
        QFile out(QString::fromLocal8Bit(argv[2]));
        if (out.open(QIODevice::WriteOnly)) out.write(QJsonDocument(championsPacket(ch::AppLimit, std::log(1e20))).toJson(QJsonDocument::Compact));
    }
    need(packet.value("status") == "ready" && packet.value("channel") == "champions" && packet.value("your_champion").toInt() == 6, "packet");
    need(packet.value("checkpoints").toArray().size() == int(r.checkpoints.size()) && packet.value("transitions").toArray().size() == 4, "packet arrays");
    need(packet.value("lengths").toArray().size() == ch::Lengths, "packet lengths");
    need(championsPacket(5).value("status") == "unavailable", "packet refused");
    need(!championsPacket(2'000'000).contains("your_champion") && championsPacket(2'000'000).value("your_ln_x").isNull(), "no height, no marker");

    const auto moved = championsWithHeight(packet, 100);
    need(moved.value("your_champion").toInt() == 30 && moved.value("checkpoints") == packet.value("checkpoints"), "another height, same sieve");
    need(!championsWithHeight(packet, std::nan("")).contains("your_champion"), "height removed");
    std::printf("PASS jumping champions: %d checks\n", checks);
    return 0;
}
