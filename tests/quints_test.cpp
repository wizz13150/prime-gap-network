// The Number Lens one quint at a time (science/quints.h): what the page may choose, and what each choice keeps.
#include "science/quints.h"

#include <cstdio>
#include <cstdlib>

using namespace pgn::science;

namespace {
int checks = 0;
void need(bool ok, const char* why)
{
    ++checks;
    if (!ok) {
        std::fprintf(stderr, "FAIL quints: %s (after %d checks)\n", why, checks);
        std::exit(1);
    }
}
QJsonObject row(const QString& start) { return {{"start", start}, {"end", start}}; }
PublishedGap gap(const QString& lower, int height, PublishedGap::Kind kind)
{
    PublishedGap out;
    out.kind = kind;
    out.height = height;
    out.lower = lower;
    out.gap = 1300;
    return out;
}
}  // namespace

int main()
{
    using Kind = PublishedGap::Kind;
    // Tickets on both sides of a boundary, one of them published twice, and one above 2e20.
    const QJsonObject reports{{"range_origin", "148000000000000000000"}, {"ticket_width", "250000000000000"}, {"height", 9}, {"disclosed", 5},
                              {"rows", QJsonArray{row("148000000000000000000"), row("148999750000000000000"), row("149000000000000000000"),
                                                  row("149000000000000000000"), row("200000000000000000000")}}};
    const auto list = quints::listOf(reports);
    need(list.size() == 5, "three quints and two hundreds");
    const auto first = list.at(0).toObject(), second = list.at(1).toObject(), hundred = list.at(3).toObject();
    need(first.value("name") == "1.48e20" && first.value("tickets") == 2 && first.value("total") == 4000, "the first quint: 4000 tickets, two held");
    need(second.value("name") == "1.49e20" && second.value("tickets") == 1, "a ticket published twice counts once");
    need(list.at(2).toObject().value("name") == "2.00e20", "a quint keeps its two decimals");
    need(hundred.value("name") == "1e20" && hundred.value("many").toBool() && hundred.value("total") == 208000, "from the first number searched to 2e20: 52 quints");

    const auto part = quints::partOf(first.value("id").toString());
    need(part.has_value(), "the page's own choice is read back");
    const auto kept = quints::only(reports, part);
    need(kept.value("rows").toArray().size() == 2 && kept.value("disclosed") == 2 && kept.value("height") == 9, "the reports of the quint, its last ticket included");
    need(quints::only(reports, {}) == reports, "the whole chain is left as it is");
    {
        const auto once = quints::once(reports);
        const auto rows = once.value("rows").toArray();
        need(rows.size() == 4 && once.value("disclosed").toInteger() == 4 && rows.at(2) == reports.value("rows").toArray().at(2)
                 && rows.at(3) == reports.value("rows").toArray().at(4), "a ticket paid by two blocks counts once");
        need(quints::once(once) == once, "tickets paid once are left as they are");
    }

    PublishedGapSnapshot chain;
    chain.height = 9;
    chain.goldBlocks = 3;
    chain.targetsQ16 = {1, 2, 3};
    chain.gaps = {gap("148000000000000000011", 1, Kind::Gold), gap("148999999999999999999", 2, Kind::Gold), gap("148500000000000000001", 2, Kind::NearMiss),
                  gap("149000000000000000001", 3, Kind::Gold)};
    const auto only = quints::only(chain, part);
    need(only.gaps.size() == 3 && only.goldBlocks == 2, "the gaps of the quint and its Gold blocks");
    need(only.height == 9 && only.targetsQ16 == chain.targetsQ16, "the blocks read and their targets stay");
    need(quints::only(chain, {}).gaps.size() == 4, "every gap of the whole chain");

    for (const char* bad : {"", "quint:", "quint:148500000000000000000", "quint:1e20", "hundred:148000000000000000000", "quint:-1", "148000000000000000000"})
        need(!quints::partOf(QString::fromLatin1(bad)), "what is no quint shows the whole chain");
    need(quints::fileMark("quint:150000000000000000000") == "-quint-1.50e20" && quints::fileMark("hundred:100000000000000000000") == "-from-1e20" &&
             quints::fileMark("").isEmpty(), "the name of the file says the part it holds");
    need(quints::listOf({}).isEmpty(), "no grid, no quint");
    std::printf("PASS quints: %d checks\n", checks);
    return 0;
}
