#pragma once

// How close together, and how far apart, the large gaps lie (Robert, 22 Dec 2026 and 1 Jan 2027). Two questions, asked of the
// complete lists only, so that every gap of the chosen length or more is there:
//   all    each gap and the next one, both of at least that length;
//   same   each gap and the next one of exactly the same length.
// The distance runs from the end of the first gap to the start of the second. Tickets that touch are read as one stretch; a
// pair is never taken across a ticket whose list is not here.
//
// The norm is that of random places: with r gaps in a stretch of N numbers, the next one comes within d with probability
// 1 - exp(-r (d + 2) / N), since it may start at the end itself and only at even distances. A pair is k sigma from the norm
// when that probability, or the one of being further, is that of a normal law beyond k. Only those pairs leave this file.
#include "science/gap_counts.h"

#include <cmath>

namespace pgn::science::close_gaps {
using gap_counts::Integer;

inline constexpr int Sigmas[] = {3, 4, 5};

// The probability of a normal law beyond k sigma, and the k of a probability.
inline double tail(double k) { return std::erfc(k / std::sqrt(2.0)) / 2; }
inline double sigmaOf(double p)
{
    if (!(p > 0)) return 38;
    double low = -38, high = 38;
    for (int i = 0; i < 80; ++i) {
        const double k = (low + high) / 2;
        (tail(k) > p ? low : high) = k;
    }
    return (low + high) / 2;
}

struct Pair {
    std::size_t first = 0, second = 0;  // places in Gaps
    quint64 distance = 0;
    double chance = 1;  // of one pair at random places, at least as close or as far
};
struct Side {
    std::array<qint64, std::size(Sigmas)> counts{};  // pairs at least that far from the norm
    std::vector<Pair> worst;                         // the most surprising first
};
struct Answer {
    qint64 pairs = 0;
    quint64 median = 0;
    Side close, far;
};

// The gaps of at least `least`, in the order of the number line.
struct Gaps {
    struct Stretch {
        std::size_t from;  // its first gap
        Integer start;
    };
    std::vector<quint64> at;     // of the lower prime, from the start of its stretch
    std::vector<quint16> size;
    std::vector<Stretch> stretches;
    qint64 tickets = 0;
    double numbers = 0;          // all the numbers searched
    Integer lower(std::size_t i) const
    {
        const auto after = std::upper_bound(stretches.begin(), stretches.end(), i, [](std::size_t a, const Stretch& b) { return a < b.from; });
        return std::prev(after)->start + at[i];
    }
};

// only: the numbers of the tickets wanted, or none for all of them.
inline Gaps read(const gap_counts::Places& places, const QJsonObject& disclosures, quint64 least, const QSet<qint64>* only = nullptr, const std::atomic_bool* stop = nullptr)
{
    const auto audited = gap_counts::auditedRanges(disclosures);
    gap_counts::detail::Lists lists(places);
    Gaps out;
    Integer end = 0;
    for (const auto& range : audited.ranges) {
        if (stop && stop->load()) return {};
        if (only && !only->contains(range.number)) continue;
        const auto found = lists.read(range);
        if (!found.counted) continue;
        const Integer start(range.start.toStdString()), stretch = out.stretches.empty() ? Integer(0) : out.stretches.back().start;
        if (out.stretches.empty() || start != end || ((Integer(range.end.toStdString()) - stretch) >> 63) != 0) out.stretches.push_back({out.at.size(), start});
        const auto low = static_cast<quint64>(out.stretches.back().start & std::numeric_limits<quint64>::max());
        for (std::size_t i = 0; i < found.list.gaps.size(); ++i) {
            if (found.list.gaps[i] < least) continue;
            if (found.list.gaps[i] > 0xffff) throw gap_counts::Unusable("a gap is out of its place");
            out.at.push_back(found.list.low[i] - low);
            out.size.push_back(quint16(found.list.gaps[i]));
        }
        end = Integer(range.end.toStdString());
        out.numbers += (end - start).convert_to<double>();
        ++out.tickets;
    }
    return out;
}

namespace detail {
// Every pair given, each with the number of gaps its norm is made of. Keeps the `most` most surprising of each side.
class Judge {
public:
    Judge(double numbers, std::size_t most) : m_numbers(numbers), m_most(most)
    {
        for (std::size_t i = 0; i < std::size(Sigmas); ++i) m_limits[i] = tail(Sigmas[i]);
    }
    void add(Pair pair, double gaps)
    {
        const double reach = gaps / m_numbers * (double(pair.distance) + 2);
        m_distances.push_back(pair.distance);
        ++m_answer.pairs;
        pair.chance = -std::expm1(-reach);
        side(m_answer.close, pair);
        pair.chance = std::exp(-reach);
        side(m_answer.far, pair);
    }
    Answer take()
    {
        for (auto* each : {&m_answer.close, &m_answer.far}) cut(*each);
        if (!m_distances.empty()) {
            const auto middle = m_distances.begin() + qsizetype(m_distances.size() / 2);
            std::nth_element(m_distances.begin(), middle, m_distances.end());
            m_answer.median = *middle;
        }
        return std::move(m_answer);
    }

private:
    static bool worse(const Pair& a, const Pair& b) { return a.chance != b.chance ? a.chance < b.chance : a.first < b.first; }
    void side(Side& to, const Pair& pair)
    {
        if (pair.chance > m_limits[0]) return;
        for (std::size_t i = 0; i < std::size(Sigmas); ++i) to.counts[i] += pair.chance <= m_limits[i];
        to.worst.push_back(pair);
        if (to.worst.size() > 8 * m_most) cut(to);
    }
    void cut(Side& to) const
    {
        std::sort(to.worst.begin(), to.worst.end(), worse);
        if (to.worst.size() > m_most) to.worst.resize(m_most);
    }
    double m_numbers;
    std::size_t m_most;
    std::array<double, std::size(Sigmas)> m_limits{};
    std::vector<quint64> m_distances;
    Answer m_answer;
};
}  // namespace detail

inline Answer neighbours(const Gaps& gaps, std::size_t most)
{
    detail::Judge judge(gaps.numbers, most);
    for (std::size_t s = 0; s < gaps.stretches.size(); ++s) {
        const auto last = s + 1 < gaps.stretches.size() ? gaps.stretches[s + 1].from : gaps.at.size();
        for (auto i = gaps.stretches[s].from + 1; i < last; ++i) judge.add({i - 1, i, gaps.at[i] - gaps.at[i - 1] - gaps.size[i - 1]}, double(gaps.at.size()));
    }
    return judge.take();
}

// How many gaps of each length, and the pairs of the same length.
inline Answer sameLength(const Gaps& gaps, std::size_t most, std::map<quint16, qint64>& counts)
{
    for (const auto size : gaps.size) ++counts[size];
    detail::Judge judge(gaps.numbers, most);
    std::vector<std::size_t> before(0x10000);  // one more than the last gap of each length; of this stretch when it lies in it
    for (std::size_t s = 0; s < gaps.stretches.size(); ++s) {
        const auto last = s + 1 < gaps.stretches.size() ? gaps.stretches[s + 1].from : gaps.at.size();
        for (auto i = gaps.stretches[s].from; i < last; ++i) {
            auto& same = before[gaps.size[i]];
            if (same > gaps.stretches[s].from) judge.add({same - 1, i, gaps.at[i] - gaps.at[same - 1] - gaps.size[i]}, double(counts[gaps.size[i]]));
            same = i + 1;
        }
    }
    return judge.take();
}

// Channel "close-gaps". Each pair: both lower primes, both lengths, the distance, its chance at random places, its sigma.
inline QJsonObject packet(const Gaps& gaps, quint64 least, std::size_t most = 250)
{
    QJsonObject out{{"channel", "close-gaps"}, {"schema", "PGN_NUMBER_LENS_CLOSE_GAPS_V1"}, {"status", gaps.tickets ? "ready" : "empty"}, {"least", qint64(least)},
                    {"tickets", gaps.tickets}, {"gaps", qint64(gaps.at.size())}, {"numbers", gaps.numbers}};
    const auto sides = [&](const Answer& answer) {
        QJsonObject said{{"pairs", answer.pairs}, {"median", double(answer.median)}};
        for (const auto& [name, side] : {std::pair<QString, const Side*>{"close", &answer.close}, {"far", &answer.far}}) {
            QJsonArray counts, rows;
            for (const auto count : side->counts) counts.append(count);
            for (const auto& pair : side->worst)
                rows.append(QJsonArray{QString::fromStdString(gaps.lower(pair.first).str()), gaps.size[pair.first], QString::fromStdString(gaps.lower(pair.second).str()), gaps.size[pair.second],
                                       QString::number(pair.distance), pair.chance, sigmaOf(pair.chance)});
            said.insert(name, QJsonObject{{"beyond", counts}, {"rows", rows}});
        }
        return said;
    };
    std::map<quint16, qint64> counts;
    out.insert("all", sides(neighbours(gaps, most)));
    out.insert("same", sides(sameLength(gaps, most, counts)));
    QJsonArray sizes;
    for (const auto& [size, count] : counts) { sizes.append(size); sizes.append(count); }
    out.insert("sizes", sizes);
    return out;
}
}  // namespace pgn::science::close_gaps
