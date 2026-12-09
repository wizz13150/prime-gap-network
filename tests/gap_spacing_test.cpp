// Number Lens, Spacing of large gaps (science/gap_spacing.h): Poisson positions are ordinary, clustered and evenly
// spread ones are not, and the real large gaps of an exact sieve are measured.
#include "science/gap_spacing.h"
#include "science/gap_spacing_json.h"

#include <QFile>
#include <QJsonDocument>

#include <cstdio>
#include <cstdlib>
#include <string>

using namespace pgn::science;
namespace sp = pgn::science::spacing;

namespace {
int checks = 0;
void need(bool ok, const char* why)
{
    ++checks;
    if (!ok) {
        std::fprintf(stderr, "FAIL gap spacing: %s (after %d checks)\n", why, checks);
        std::exit(1);
    }
}
}  // namespace

int main(int argc, char** argv)
{
    // Pieces.
    need(sp::normalised({0.5, 0.1, 0.9}) == std::vector<double>{0.4 * 3, 0.4 * 3} || std::abs(sp::normalised({0.5, 0.1, 0.9})[0] - 1.2) < 1e-12,
         "spacings times their count");
    need(sp::normalised({0.1, 0.2}).empty(), "fewer than 3 positions: nothing");
    need(sp::binOf(0.001) == 0 && sp::binOf(100) == sp::Bins - 1 && sp::binOf(1.0) == sp::Bins * 2 / 3, "log bins");
    need(std::abs(sp::binEdge(0) - 0.01) < 1e-12 && std::abs(sp::binEdge(sp::Bins) - 10) < 1e-9, "bin edges");
    const auto even = sp::measure({1, 1, 1, 1});
    need(even.cv == 0 && even.shortShare == 0 && std::abs(even.histogram[std::size_t(sp::binOf(1))] - 1) < 1e-12, "measure");
    need(!sp::analyse({{0.1, 0.5, 0.9}}).error.isEmpty() && !sp::analyse({}).error.isEmpty(), "too few");

    // Poisson tickets: ordinary.
    extremes::Rng rng(5);
    std::vector<std::vector<double>> poisson, clustered, regular;
    for (int t = 0; t < 100; ++t) {
        std::vector<double> a, b, c;
        for (int i = 0; i < 30; ++i) a.push_back(rng.uniform());
        for (int i = 0; i < 15; ++i) {  // pairs of close gaps
            const double u = rng.uniform() * 0.99;
            b.push_back(u);
            b.push_back(u + 0.002 * rng.uniform());
        }
        for (int i = 0; i < 30; ++i) c.push_back((i + 0.5 + 0.2 * (rng.uniform() - 0.5)) / 30);  // nearly even
        poisson.push_back(a);
        clustered.push_back(b);
        regular.push_back(c);
    }
    const auto p = sp::analyse(poisson, 199);
    std::printf("poisson: cv %.3f (worlds %.3f) %+.2f sigma, short %.3f (%.3f) %+.2f\n", p.observed.cv, p.poissonCv, p.cv.c.sigmas,
                p.observed.shortShare, p.poissonShort, p.shortShare.c.sigmas);
    need(std::abs(p.cv.c.sigmas) < 3 && std::abs(p.shortShare.c.sigmas) < 3 && std::abs(p.poissonCv - 1) < 0.05, "Poisson positions are ordinary");
    double sum = 0;
    for (const double v : p.expected) sum += v;
    need(std::abs(sum - 1) < 1e-9 && p.expected.size() == std::size_t(sp::Bins), "the expected histogram adds to 1");
    const auto c = sp::analyse(clustered, 99);
    need(c.observed.cv > 1.3 && c.cv.c.atFloor && c.shortShare.c.atFloor && c.observed.shortShare > 0.4, "clusters are found");
    const auto r = sp::analyse(regular, 99);
    need(r.observed.cv < 0.3 && r.cv.c.atFloor && r.cv.c.sigmas < 0 && r.observed.shortShare == 0, "keeping apart is found");

    // The exact sieve: 100 tickets of 100 000 from 10^9, gaps of 100 or more.
    const auto tickets = spacingSieveTickets();
    double gaps = 0;
    bool inside = true;
    for (const auto& t : tickets) {
        gaps += double(t.size());
        for (const double u : t) inside = inside && u >= 0 && u < 1;
    }
    need(inside, "positions inside their ticket");
    const auto s = sp::analyse(tickets, 199);
    std::printf("sieve from 1e9: %.0f gaps of 100+ in 100 tickets; cv %.3f (Poisson %.3f) %+.2f sigma; short %.3f (%.3f) %+.2f sigma\n", gaps,
                s.observed.cv, s.poissonCv, s.cv.c.sigmas, s.observed.shortShare, s.poissonShort, s.shortShare.c.sigmas);
    need(gaps > 1500 && gaps < 6000, "about 30 large gaps a ticket");
    need(s.error.isEmpty() && std::abs(s.observed.cv - 1) < 0.15, "real large gaps are close to Poisson");

    // Packets.
    const auto packet = spacingSievePacket(49);
    if (argc == 3 && std::string(argv[1]) == "--json") {
        QFile out(QString::fromLocal8Bit(argv[2]));
        if (out.open(QIODevice::WriteOnly)) out.write(QJsonDocument(spacingSievePacket()).toJson(QJsonDocument::Compact));
    }
    need(packet.value("status") == "ready" && packet.value("schema") == "PGN_NUMBER_LENS_SPACING_V1" && packet.value("source") == "sieve", "sieve packet");
    need(packet.value("histogram").toArray().size() == sp::Bins && packet.value("edges").toArray().size() == sp::Bins + 1, "packet arrays");
    ExtremeInput input;
    input.placements = poisson;
    need(spacingFor("own", input, 19).value("label") == OwnReportLabel && spacingFor("own", input, 19).value("status") == "ready", "own packet");
    input.error = "hidden";
    need(spacingFor("chain", input).value("status") == "unavailable", "unavailable input");

    std::printf("PASS gap spacing: %d checks\n", checks);
    return 0;
}
