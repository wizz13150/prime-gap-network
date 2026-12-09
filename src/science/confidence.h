#pragma once
// Can I trust a pattern? (study of 9 Dec 2026, step 13): three tools.
// - Spot the real data (a line-up, Buja et al. 2009): the real picture hidden among 8 pictures of a null model. If the
//   eye finds it more often than one time in nine, the pattern is real for that null. Where the real picture goes is
//   drawn from a seed the page picks at random, never from the data.
// - Surprise board: the verdicts of every view on one rule, corrected together for the number of looks (Holm).
// - Findings notebook: pinned patterns with their null model and seed, exported as a checked JSON file.

#include "science/exact_sieve.h"
#include "science/gap_extremes.h"
#include "science/null_models.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QString>

#include <algorithm>
#include <cmath>
#include <optional>
#include <vector>

namespace pgn::science::confidence {

inline constexpr int Panels = 9;
inline constexpr std::uint64_t LineupStart = 1000000000, LineupWidth = 3000000;
inline constexpr int LengthBins = 72;   // gap lengths 1 to 72
inline constexpr int PairBins = 20;     // gaps 2, 4, ..., 40 on each axis

using Picture = std::vector<double>;  // shares, row by row

// Where the real picture goes: a function of the seed alone.
inline int realPosition(std::uint64_t seed, const QString& kind)
{
    std::uint64_t salt = 0;
    for (const QChar c : kind) salt = salt * 131 + c.unicode();
    extremes::Rng rng(seed ^ (salt * 0x9E3779B97F4A7C15ULL));
    return int(rng.below(Panels));
}

inline std::vector<double> sieveGaps(std::uint64_t start = LineupStart, std::uint64_t width = LineupWidth)
{
    std::vector<double> gaps;
    std::uint64_t previous = 0;
    sieve::forEachPrime(start, start + width, [&](std::uint64_t p) {
        if (previous) gaps.push_back(double(p - previous));
        previous = p;
        return true;
    });
    return gaps;
}

// Cramér: every integer of the same window is "prime" with chance 1 / ln n.
inline std::vector<double> cramerGaps(extremes::Rng& rng, std::uint64_t start = LineupStart, std::uint64_t width = LineupWidth)
{
    std::vector<double> gaps;
    std::uint64_t previous = 0;
    for (std::uint64_t n = start; n < start + width; ++n)
        if (rng.uniform() < 1 / std::log(double(n))) {
            if (previous) gaps.push_back(double(n - previous));
            previous = n;
        }
    return gaps;
}

inline Picture lengths(const std::vector<double>& gaps)
{
    auto out = Picture(std::size_t(LengthBins), 0.0);
    for (const double g : gaps)
        if (g >= 1 && g <= LengthBins) out[std::size_t(g - 1)] += 1;
    for (auto& v : out) v /= std::max<double>(1, double(gaps.size()));
    return out;
}

inline Picture pairs(const std::vector<double>& gaps)
{
    auto out = Picture(std::size_t(PairBins * PairBins), 0.0);
    double n = 0;
    for (std::size_t i = 0; i + 1 < gaps.size(); ++i) {
        const int a = int(gaps[i]) / 2 - 1, b = int(gaps[i + 1]) / 2 - 1;
        if (int(gaps[i]) % 2 || int(gaps[i + 1]) % 2 || a < 0 || b < 0 || a >= PairBins || b >= PairBins) continue;
        out[std::size_t(a * PairBins + b)] += 1;
        n += 1;
    }
    for (auto& v : out) v /= std::max(1.0, n);
    return out;
}

struct Lineup {
    QString kind;  // "lengths" (null: Cramér) or "pairs" (null: the same gaps shuffled)
    std::vector<Picture> panels;
    int answer = -1;
    QString error;
};

inline Lineup lineup(const QString& kind, std::uint64_t seed)
{
    Lineup out;
    out.kind = kind;
    if (kind != QLatin1String("lengths") && kind != QLatin1String("pairs")) {
        out.error = QStringLiteral("Unknown line-up.");
        return out;
    }
    const auto real = sieveGaps();
    out.answer = realPosition(seed, kind);
    extremes::Rng rng(seed);
    for (int i = 0; i < Panels; ++i) {
        if (i == out.answer) {
            out.panels.push_back(kind == QLatin1String("lengths") ? lengths(real) : pairs(real));
            continue;
        }
        if (kind == QLatin1String("lengths")) {
            out.panels.push_back(lengths(cramerGaps(rng)));
        } else {
            auto shuffled = real;
            for (std::size_t k = shuffled.size(); k > 1; --k) std::swap(shuffled[k - 1], shuffled[rng.below(k)]);
            out.panels.push_back(pairs(shuffled));
        }
    }
    return out;
}

// Surprise board: one entry per look, its p-value; Holm across all of them.
struct Look {
    QString key, label;
    double p = std::nan(""), sigmas = std::nan(""), adjustedP = std::nan(""), adjustedSigmas = std::nan("");
    const char* zone = "";
};
inline std::vector<Look> board(std::vector<Look> looks)
{
    std::vector<nulls::Look> raw;
    for (const auto& l : looks) raw.push_back({l.key.toStdString(), l.p});
    const auto corrected = nulls::correctLooks(raw);
    for (std::size_t i = 0; i < looks.size(); ++i) {
        looks[i].sigmas = std::isfinite(looks[i].p) ? nulls::sigmasFromP(looks[i].p) : std::nan("");
        looks[i].adjustedP = corrected[i].adjustedP;
        looks[i].adjustedSigmas = corrected[i].adjustedSigmas;
        looks[i].zone = nulls::zoneName(corrected[i].zone);
    }
    return looks;
}

// Findings notebook: only known fields, bounded, cleaned; anything else is dropped.
inline constexpr int MaxFindings = 200;
inline std::optional<QByteArray> findingsFile(const QJsonArray& findings, QString* error = nullptr)
{
    const auto fail = [&](const char* why) {
        if (error) *error = QString::fromLatin1(why);
        return std::optional<QByteArray>{};
    };
    if (findings.isEmpty()) return fail("the notebook is empty");
    if (findings.size() > MaxFindings) return fail("too many findings (200 at most)");
    static const QRegularExpression viewPattern(QStringLiteral("^[a-z][a-z0-9-]{0,40}$")), seedPattern(QStringLiteral("^[0-9]{1,20}$"));
    QJsonArray clean;
    for (const auto& value : findings) {
        if (!value.isObject()) return fail("a finding is not an object");
        const auto f = value.toObject();
        const auto text = [&](const char* key, int limit) { return f.value(key).toString().left(limit); };
        if (!viewPattern.match(f.value("view").toString()).hasMatch()) return fail("a finding names no view");
        QJsonObject entry{{"view", f.value("view").toString()}, {"title", text("title", 200)}, {"note", text("note", 2000)},
                          {"source", text("source", 20)}, {"model", text("model", 200)}, {"when", text("when", 40)}};
        if (f.contains("seed")) {
            if (!seedPattern.match(f.value("seed").toString()).hasMatch()) return fail("a seed is not a number");
            entry.insert("seed", f.value("seed").toString());
        }
        for (const char* key : {"sigmas", "adjusted_sigmas", "p", "worlds"}) {
            const auto v = f.value(key);
            if (v.isDouble() && std::isfinite(v.toDouble())) entry.insert(key, v.toDouble());
        }
        clean.append(entry);
    }
    const QJsonObject file{{"schema", "PGN_NUMBER_LENS_FINDINGS_V1"}, {"made_by", "PGN Horizon · Number Lens"},
                           {"how_to_check", "Open the view named in each finding, choose the same data, null model and seed, and compare the verdict."},
                           {"findings", clean}};
    return QJsonDocument(file).toJson(QJsonDocument::Indented);
}

}  // namespace pgn::science::confidence
