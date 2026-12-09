#pragma once
// Benchmark tab · the result document and its first filter (study of 9 Dec 2026, sections 3.4 and 3.5 filter 1,
// plan step 7). The document is compact JSON with sorted keys (the Social rule), at most 3,000 bytes. Every
// application checks it on arrival: exact schema, the chain, a recent anchor block, a known workload, and
// figures that agree with each other: each rate is the median of the passes it lists, each spread is
// recomputed, each score is the workload's formula, and the flags say what the figures say. Anyone can redo
// the computation from the passes. The signature itself is the wallet's (as for Social messages) and is
// checked by the transport, not here.

#include "mining/benchmark_score.h"

#include <QByteArray>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSet>
#include <QString>
#include <QStringList>

#include <cmath>
#include <vector>

namespace pgn::mining::bench {

inline constexpr int ResultMaxBytes = 3000;
inline constexpr int MinPasses = 3, MaxPasses = 7, MaxGpus = 16;

struct ResultContext {
    QString genesis;
    QString workloadId, workloadSha256;
    double referenceRate = 0;          // the workload's reference machine (score 1000)
    qint64 tipHeight = 0, oldestAnchorHeight = 0;  // the caller turns "24 hours" into a height
};

inline QByteArray resultCanonical(const QJsonObject& o) { return QJsonDocument(o).toJson(QJsonDocument::Compact); }

namespace result_detail {
inline bool hex(const QJsonValue& v, int length)
{
    static const QRegularExpression lower(QStringLiteral("\\A[0-9a-f]+\\z"));
    const auto s = v.toString();
    return v.isString() && s.size() == length && lower.match(s).hasMatch();
}
inline bool text(const QJsonValue& v, int maxLength)
{
    if (!v.isString()) return false;
    const auto s = v.toString();
    if (s.isEmpty() || s.size() > maxLength) return false;
    for (const auto c : s)
        if (c.unicode() < 32 || c.unicode() > 126) return false;
    return true;
}
inline bool integer(const QJsonValue& v, qint64 low, qint64 high)
{
    if (!v.isDouble()) return false;
    const double d = v.toDouble();
    return std::floor(d) == d && d >= double(low) && d <= double(high);
}
inline bool number(const QJsonValue& v) { return v.isDouble() && std::isfinite(v.toDouble()) && v.toDouble() >= 0; }
inline bool keys(const QJsonObject& o, QSet<QString> expected, const QSet<QString>& optional = {})
{
    for (const auto& k : o.keys()) {
        if (expected.remove(k)) continue;
        if (!optional.contains(k)) return false;
    }
    return expected.isEmpty();
}
inline bool close(double a, double b) { return std::abs(a - b) <= 1e-9 * std::max(1.0, std::max(std::abs(a), std::abs(b))); }

// A trial: {score, rate, mad_pct, passes, verdict}; also index for a GPU trial. Empty when consistent.
inline QString trialError(const QJsonValue& value, const ResultContext& c, bool gpu, bool& unstable, bool& throttled)
{
    if (!value.isObject()) return QStringLiteral("trial is not an object");
    const auto t = value.toObject();
    QSet<QString> expected{"score", "rate", "mad_pct", "passes", "verdict"};
    if (gpu) expected.insert("index");
    if (!keys(t, expected)) return QStringLiteral("unexpected trial fields");
    if (gpu && !integer(t.value("index"), 0, MaxGpus - 1)) return QStringLiteral("invalid GPU index");
    const auto passes = t.value("passes").toArray();
    if (!t.value("passes").isArray() || passes.size() < MinPasses || passes.size() > MaxPasses) return QStringLiteral("3 to 7 passes required");
    std::vector<double> rates;
    for (const auto p : passes) {
        if (!number(p) || !(p.toDouble() > 0)) return QStringLiteral("invalid pass rate");
        rates.push_back(p.toDouble());
    }
    for (const char* k : {"score", "rate", "mad_pct"})
        if (!number(t.value(QLatin1String(k)))) return QStringLiteral("invalid trial figure");
    const double rate = median(rates);
    if (!close(t.value("rate").toDouble(), rate)) return QStringLiteral("rate is not the median of the passes");
    const double spread = 100 * medianAbsoluteDeviation(rates) / rate;
    if (std::abs(t.value("mad_pct").toDouble() - spread) > 1e-6) return QStringLiteral("spread does not match the passes");
    if (!close(t.value("score").toDouble(), score(rate, c.referenceRate))) return QStringLiteral("score is not the workload's formula");
    const auto verdict = t.value("verdict").toString();
    if (verdict != "Stable" && verdict != "Warming" && verdict != "Throttled") return QStringLiteral("unknown verdict");
    unstable = unstable || spread > MaxSpreadPercent;
    throttled = throttled || verdict == "Throttled";
    return {};
}
}  // namespace result_detail

// Empty when the document passes filter 1; otherwise a sentence its author can read.
inline QString resultError(const QByteArray& bytes, const ResultContext& c)
{
    using namespace result_detail;
    if (bytes.size() > ResultMaxBytes) return QStringLiteral("result exceeds 3000 bytes");
    QJsonParseError parse;
    const auto document = QJsonDocument::fromJson(bytes, &parse);
    if (parse.error != QJsonParseError::NoError || !document.isObject() || resultCanonical(document.object()) != bytes)
        return QStringLiteral("one canonical JSON document required");
    const auto o = document.object();
    if (!keys(o, {"v", "genesis", "sender_script", "signing_address", "device", "created_ms", "nonce", "anchor", "workload",
                  "engine", "horizon", "machine", "mode", "answers", "flags"},
              {"cpu", "gpu", "combined", "hold_pct"}))
        return QStringLiteral("unexpected result fields");
    if (!integer(o.value("v"), 1, 1)) return QStringLiteral("unknown result version");
    if (o.value("genesis").toString() != c.genesis) return QStringLiteral("result of another chain");
    if (!hex(o.value("sender_script"), 44) || !o.value("sender_script").toString().startsWith("0014") ||
        !text(o.value("signing_address"), 100) || !hex(o.value("device"), 32) || !hex(o.value("nonce"), 64) ||
        !integer(o.value("created_ms"), 0, 9007199254740991LL))
        return QStringLiteral("invalid signer fields");

    const auto anchor = o.value("anchor").toObject();
    if (!keys(anchor, {"height", "blockhash"}) || !hex(anchor.value("blockhash"), 64) ||
        !integer(anchor.value("height"), 0, 9007199254740991LL))
        return QStringLiteral("invalid anchor");
    const auto height = qint64(anchor.value("height").toDouble());
    if (height > c.tipHeight) return QStringLiteral("anchor block is not known yet");
    if (height < c.oldestAnchorHeight) return QStringLiteral("anchor block is more than 24 hours old");

    const auto workload = o.value("workload").toObject();
    if (!keys(workload, {"id", "sha256"}) || workload.value("id").toString() != c.workloadId ||
        workload.value("sha256").toString() != c.workloadSha256)
        return QStringLiteral("unknown workload");

    const auto engine = o.value("engine").toObject();
    if (!keys(engine, {"image_sha256", "source_manifest_sha256", "version", "profile_k", "arch"}) ||
        !hex(engine.value("image_sha256"), 64) || !hex(engine.value("source_manifest_sha256"), 64) ||
        !text(engine.value("version"), 32) || !integer(engine.value("profile_k"), 0, 1 << 20) || !text(engine.value("arch"), 16))
        return QStringLiteral("invalid engine identity");
    if (!text(o.value("horizon"), 32)) return QStringLiteral("invalid Horizon version");

    const auto machine = o.value("machine").toObject();
    if (!keys(machine, {"fingerprint", "cpu", "gpu", "ram_gb", "os", "form", "power"}) || !hex(machine.value("fingerprint"), 64) ||
        !integer(machine.value("ram_gb"), 0, 1 << 16))
        return QStringLiteral("invalid machine");
    const auto cpu = machine.value("cpu").toObject();
    if (!keys(cpu, {"vendor", "model", "threads"}) || !text(cpu.value("vendor"), 16) || !text(cpu.value("model"), 64) ||
        !integer(cpu.value("threads"), 1, 4096))
        return QStringLiteral("invalid CPU");
    const auto gpus = machine.value("gpu").toArray();
    if (!machine.value("gpu").isArray() || gpus.size() > MaxGpus) return QStringLiteral("invalid GPU list");
    for (const auto g : gpus) {
        const auto card = g.toObject();
        if (!keys(card, {"vendor", "model", "vram_gb"}) || !text(card.value("vendor"), 16) || !text(card.value("model"), 64) ||
            !integer(card.value("vram_gb"), 0, 4096))
            return QStringLiteral("invalid GPU");
    }
    const auto os = machine.value("os").toObject();
    if (!keys(os, {"family", "version", "arch"}) || !text(os.value("family"), 16) || !text(os.value("version"), 32) ||
        !text(os.value("arch"), 16))
        return QStringLiteral("invalid system");
    const auto form = machine.value("form").toString(), power = machine.value("power").toString();
    if (form != "laptop" && form != "desktop" && form != "server") return QStringLiteral("invalid form");
    if (power != "mains" && power != "battery" && power != "saver") return QStringLiteral("invalid power");

    const auto mode = o.value("mode").toString();
    if (mode != "quick" && mode != "full") return QStringLiteral("invalid mode");
    if (o.contains("hold_pct") != (mode == "full")) return QStringLiteral("holding belongs to the full mode only");
    if (o.contains("hold_pct") && (!number(o.value("hold_pct")) || o.value("hold_pct").toDouble() > 150))
        return QStringLiteral("invalid holding");
    if (!hex(o.value("answers"), 64)) return QStringLiteral("invalid answers digest");

    bool unstable = false, throttled = false;
    if (!o.contains("cpu") && !o.contains("gpu") && !o.contains("combined")) return QStringLiteral("no trial");
    for (const char* k : {"cpu", "combined"})
        if (o.contains(QLatin1String(k)))
            if (const auto e = trialError(o.value(QLatin1String(k)), c, false, unstable, throttled); !e.isEmpty()) return e;
    if (o.contains("gpu")) {
        const auto trials = o.value("gpu").toArray();
        if (!o.value("gpu").isArray() || trials.isEmpty()) return QStringLiteral("invalid GPU trials");
        QSet<int> seen;
        for (const auto t : trials) {
            if (const auto e = trialError(t, c, true, unstable, throttled); !e.isEmpty()) return e;
            const int index = t.toObject().value("index").toInt();
            if (index >= gpus.size() || seen.contains(index)) return QStringLiteral("GPU trial for an unknown or repeated card");
            seen.insert(index);
        }
    }

    const auto flagList = o.value("flags").toArray();
    if (!o.value("flags").isArray()) return QStringLiteral("invalid flags");
    QStringList flags;
    for (const auto f : flagList) flags << f.toString();
    QStringList expected;
    if (power != "mains") expected << QStringLiteral("battery");
    if (throttled) expected << QStringLiteral("throttled");
    if (unstable) expected << QStringLiteral("unstable");
    if (flags != expected) return QStringLiteral("flags do not say what the figures say");
    return {};
}

// The unique key of a result on the community board: (miner key, machine, workload).
struct ResultKey {
    QString owner, fingerprint, workload;
};
inline ResultKey resultKey(const QJsonObject& o)
{
    return {o.value("sender_script").toString(), o.value("machine").toObject().value("fingerprint").toString(),
            o.value("workload").toObject().value("id").toString()};
}

}  // namespace pgn::mining::bench
