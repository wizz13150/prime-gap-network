// Number Lens, Can I trust a pattern? (science/confidence.h): where the real picture of a line-up goes, the pictures
// themselves, Holm's correction on cases worked by hand, and the findings file.
#include "science/confidence.h"
#include "science/confidence_json.h"

#include <QFile>
#include <QJsonDocument>

#include <cstdio>
#include <cstdlib>
#include <string>

using namespace pgn::science;
namespace cf = pgn::science::confidence;

namespace {
int checks = 0;
void need(bool ok, const char* why)
{
    ++checks;
    if (!ok) {
        std::fprintf(stderr, "FAIL confidence: %s (after %d checks)\n", why, checks);
        std::exit(1);
    }
}
bool near(double a, double b) { return std::abs(a - b) < 1e-12; }
}  // namespace

int main(int argc, char** argv)
{
    // The real picture's place: from the seed alone, every place about as often, not guessable from the seed's parity
    // or neighbours.
    int seen[cf::Panels] = {};
    int sameAsNext = 0;
    for (std::uint64_t s = 1; s <= 9000; ++s) {
        const int at = cf::realPosition(s, "lengths");
        need(at >= 0 && at < cf::Panels, "a place among the nine");
        ++seen[at];
        sameAsNext += at == cf::realPosition(s + 1, "lengths");
    }
    for (const int n : seen) need(n > 880 && n < 1120, "each place about one time in nine");
    std::printf("places over 9000 seeds:");
    for (const int n : seen) std::printf(" %d", n);
    std::printf("; next seed same place %d (about 1000 by chance)\n", sameAsNext);
    need(sameAsNext > 880 && sameAsNext < 1120, "the next seed tells nothing");
    need(cf::realPosition(42, "lengths") == cf::realPosition(42, "lengths"), "same seed, same place");
    int differ = 0;
    for (std::uint64_t s = 1; s <= 100; ++s) differ += cf::realPosition(s, "lengths") != cf::realPosition(s, "pairs");
    need(differ > 70, "each line-up hides its real picture on its own");

    // The pictures.
    const auto real = cf::sieveGaps();
    std::printf("sieve: %zu gaps from 10^9 over 3 000 000\n", real.size());
    need(real.size() > 140000 && real.size() < 150000, "about 3e6 / ln(1e9) gaps");
    const auto l = cf::lineup("lengths", 1234);
    need(l.error.isEmpty() && int(l.panels.size()) == cf::Panels, "nine panels");
    need(l.panels[std::size_t(l.answer)] == cf::lengths(real), "the real picture where the answer says");
    for (int i = 0; i < cf::Panels; ++i)
        if (i != l.answer) need(l.panels[std::size_t(i)][0] > 0.01, "Cramér worlds have gaps of 1 (odd lengths)");
    need(l.panels[std::size_t(l.answer)][0] == 0 && l.panels[std::size_t(l.answer)][2] == 0, "real primes above 3: no gap of 1 or 3");
    const auto p = cf::lineup("pairs", 1234);
    need(p.panels[std::size_t(p.answer)] == cf::pairs(real), "the real pairs where the answer says");
    double total = 0;
    for (const double v : p.panels[std::size_t(p.answer)]) total += v;
    need(std::abs(total - 1) < 1e-9, "shares add up to 1");
    // Lemke Oliver & Soundararajan: equal consecutive gaps are rarer than in shuffled order.
    double diagonalReal = 0, diagonalShuffled = 0;
    for (int a = 0; a < cf::PairBins; ++a) {
        diagonalReal += p.panels[std::size_t(p.answer)][std::size_t(a * cf::PairBins + a)];
        for (int i = 0; i < cf::Panels; ++i)
            if (i != p.answer) diagonalShuffled += p.panels[std::size_t(i)][std::size_t(a * cf::PairBins + a)] / (cf::Panels - 1);
    }
    std::printf("equal consecutive gaps: real %.4f, shuffled %.4f\n", diagonalReal, diagonalShuffled);
    need(diagonalReal < diagonalShuffled, "real primes repeat a gap less often than shuffled ones");
    need(cf::lineup("other", 1).error.size() > 0, "only the offered line-ups");
    need(lineupFor("lengths", "12x").value("status") == "unavailable", "a seed must be a number");
    need(lineupFor("lengths", "77").value("status") == "ready", "packet");

    // Holm, worked by hand.
    auto b = cf::board({{"a", "", 0.01}});
    need(near(b[0].adjustedP, 0.01), "one look: unchanged");
    b = cf::board({{"a", "", 0.01}, {"b", "", 0.04}});
    need(near(b[0].adjustedP, 0.02) && near(b[1].adjustedP, 0.04), "two looks: 0.02 and 0.04");
    b = cf::board({{"a", "", 0.03}, {"b", "", 0.01}, {"c", "", 0.02}});
    need(near(b[1].adjustedP, 0.03) && near(b[2].adjustedP, 0.04) && near(b[0].adjustedP, 0.04), "three looks: 0.03, 0.04, 0.04");
    std::vector<cf::Look> forty;
    for (int i = 0; i < 40; ++i) forty.push_back({QString::number(i), "", 0.0027});
    b = cf::board(forty);
    need(b[0].sigmas > 2.99 && b[0].sigmas < 3.01, "p 0.0027 is 3 sigma");
    need(near(b[0].adjustedP, 0.108) && std::string(b[0].zone) == "ordinary", "forty looks at 3 sigma: ordinary once corrected");
    const auto packet = surpriseFor(QJsonArray{QJsonObject{{"key", "x"}, {"p", 0.01}}, QJsonObject{{"key", "bad"}, {"p", 2}},
                                               QJsonObject{{"key", "y"}, {"p", 0.04}}});
    need(packet.value("count").toInt() == 2, "a p-value above 1 is not a look");

    // The findings file.
    QString why;
    need(!cf::findingsFile({}, &why) && why.contains("empty"), "an empty notebook is not saved");
    need(!cf::findingsFile(QJsonArray{QJsonObject{{"view", "Bad View"}}}, &why), "a view must be named as the page names it");
    need(!cf::findingsFile(QJsonArray{QJsonObject{{"view", "ticket-map"}, {"seed", "12; rm"}}}, &why), "a seed must be a number");
    const auto file = cf::findingsFile(QJsonArray{QJsonObject{{"view", "ticket-map"}, {"title", "One cloud"}, {"seed", "20261209"},
                                                              {"sigmas", 0.4}, {"secret", "dropped"}, {"note", QString(5000, 'x')}}});
    need(file.has_value(), "a finding is saved");
    const auto doc = QJsonDocument::fromJson(*file).object();
    const auto f = doc.value("findings").toArray().first().toObject();
    need(doc.value("schema") == "PGN_NUMBER_LENS_FINDINGS_V1" && f.value("seed") == "20261209" && f.value("sigmas").toDouble() == 0.4,
         "its fields kept");
    need(!f.contains("secret") && f.value("note").toString().size() == 2000, "unknown fields dropped, long notes cut");

    if (argc == 3 && std::string(argv[1]) == "--json") {
        QFile out(QString::fromLocal8Bit(argv[2]));
        if (out.open(QIODevice::WriteOnly)) out.write(QJsonDocument(lineupFor("lengths", "77")).toJson(QJsonDocument::Compact));
    }
    std::printf("PASS confidence: %d checks\n", checks);
    return 0;
}
