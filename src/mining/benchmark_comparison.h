#pragma once
// Benchmark tab · the Comparison screen's figures (study of 9 Dec 2026, section 3, plan step 9). Pure: no
// widgets, no network. A result document already checked by resultError (filter 1) becomes board entries,
// one per trial, and the three scores never mix: the board's workload key is "<workload>/gpu", "/cpu" or
// "/combined". Each GPU of a machine is its own entry (fingerprint#index), so two cards never overwrite each
// other. The screen then draws one band per model, fastest first, and always keeps the reader's own machine
// in view, even when a search hides its model.

#include "mining/benchmark_board.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include <algorithm>
#include <optional>
#include <string>
#include <vector>

namespace pgn::mining::bench {

enum class TrialKind { Gpu, Cpu, Combined };

inline const char* trialName(TrialKind t)
{
    switch (t) {
    case TrialKind::Gpu: return "gpu";
    case TrialKind::Cpu: return "cpu";
    case TrialKind::Combined: return "combined";
    }
    return "";
}

inline std::string trialWorkload(const std::string& workload, TrialKind t) { return workload + "/" + trialName(t); }

namespace comparison_detail {
inline std::string lower(QString s) { return s.simplified().toLower().toStdString(); }
inline std::string deviceModel(const QJsonObject& device)
{
    return lower(device.value("vendor").toString() + QLatin1Char(' ') + device.value("model").toString());
}
}  // namespace comparison_detail

// One entry per trial of a checked document. `currentEngine` is false for a result measured with an engine
// older than the reader's: it stays listed, out of the ranking.
inline std::vector<BoardEntry> boardEntries(const QJsonObject& doc, bool currentEngine)
{
    using namespace comparison_detail;
    const auto machine = doc.value("machine").toObject();
    const auto flags = doc.value("flags").toArray();
    BoardEntry base;
    base.owner = doc.value("sender_script").toString().toStdString();
    base.fingerprint = machine.value("fingerprint").toString().toStdString();
    base.anchorHeight = qint64(doc.value("anchor").toObject().value("height").toDouble());
    base.createdMs = qint64(doc.value("created_ms").toDouble());
    base.currentEngine = currentEngine;
    base.battery = machine.value("power").toString() != QLatin1String("mains");
    base.throttled = flags.contains(QStringLiteral("throttled"));
    base.unstable = flags.contains(QStringLiteral("unstable"));
    const auto workload = doc.value("workload").toObject().value("id").toString().toStdString();
    const auto cpuModel = deviceModel(machine.value("cpu").toObject());
    const auto gpus = machine.value("gpu").toArray();

    std::vector<BoardEntry> out;
    if (doc.contains("cpu")) {
        auto e = base;
        e.workload = trialWorkload(workload, TrialKind::Cpu);
        e.model = cpuModel;
        e.score = doc.value("cpu").toObject().value("score").toDouble();
        out.push_back(e);
    }
    for (const auto t : doc.value("gpu").toArray()) {
        const auto trial = t.toObject();
        const int index = trial.value("index").toInt();
        auto e = base;
        e.workload = trialWorkload(workload, TrialKind::Gpu);
        e.fingerprint += "#" + std::to_string(index);
        e.model = deviceModel(gpus.at(index).toObject());
        e.score = trial.value("score").toDouble();
        out.push_back(e);
    }
    if (doc.contains("combined")) {
        auto e = base;
        e.workload = trialWorkload(workload, TrialKind::Combined);
        std::string model = cpuModel;
        for (const auto g : gpus) model += " + " + deviceModel(g.toObject());
        e.model = model;
        e.score = doc.value("combined").toObject().value("score").toDouble();
        out.push_back(e);
    }
    return out;
}

struct Band {
    std::string model;
    double median = 0;
    int machines = 0, keys = 0;
    bool fewMeasurements = true;
    bool mine = false;
};

struct Comparison {
    std::vector<Band> bands;             // fastest first
    std::optional<double> mineScore;
    std::optional<Standing> mineStanding;
    double minePercent = -1;             // share of ranked machines slower than mine; -1 when not ranked
    bool empty() const { return bands.empty(); }
};

// The bands for one trial ("W1/gpu"...). `search` keeps the models containing it (case ignored); the reader's
// own model always stays.
inline Comparison compare(const Board& board, const std::string& workloadKey, const QString& search,
                          const std::optional<BoardEntry>& mine)
{
    Comparison out;
    const auto needle = search.simplified().toLower().toStdString();
    for (const auto& s : board.models(workloadKey)) {
        const bool own = mine && mine->workload == workloadKey && mine->model == s.model;
        if (!own && !needle.empty() && s.model.find(needle) == std::string::npos) continue;
        out.bands.push_back({s.model, s.median, s.machines, s.keys, s.fewMeasurements, own});
    }
    std::stable_sort(out.bands.begin(), out.bands.end(),
                     [](const Band& a, const Band& b) { return a.median != b.median ? a.median > b.median : a.model < b.model; });
    if (mine && mine->workload == workloadKey) {
        out.mineScore = mine->score;
        out.mineStanding = board.standing(*mine);
        if (*out.mineStanding == Standing::Ranked) out.minePercent = board.rankPercent(workloadKey, mine->score);
    }
    return out;
}

// The sentence under the reader's own line.
inline QString mineSentence(const Comparison& c)
{
    if (!c.mineScore) return QStringLiteral("Run the benchmark to see your machine here.");
    switch (*c.mineStanding) {
    case Standing::Implausible: return QStringLiteral("Your result is above what this workload allows: it is not ranked.");
    case Standing::ToCheck: return QStringLiteral("Your result is far above others of the same model: it is listed, to check, not ranked.");
    case Standing::Unranked: return QStringLiteral("Not ranked: measured on battery, while throttled, unsteady, or with an older engine.");
    case Standing::Ranked: break;
    }
    if (c.minePercent < 0) return QStringLiteral("You are the first ranked machine for this trial.");
    return QStringLiteral("Faster than %1 % of ranked machines.").arg(qRound(c.minePercent));
}

}  // namespace pgn::mining::bench
