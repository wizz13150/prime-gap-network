#pragma once
// Benchmark tab · the PGN Mark W1 workload, CPU side (study of 9 Dec 2026, section 2.2; plan step 3).
// data/benchmark/W1-cpu.json is made by tools/build_benchmark_workload.py: 64 slices of 10 billion positions, each
// centred on a real prime gap found by GPU mining on chain 27fef3c5, with the answer the shipped CPU controller gives
// for it: counts and the retained gaps themselves (made on ALEX, made again on WIZZ: same file). The SHA-256 identifies the table; it is not a signature. Its SHA-256 is the workload's identity: scores are compared
// only within the same table. This reader refuses any table whose digest, schema or slices do not hold.
#include "mining/benchmark_cpu_runner.h"

#include <QByteArray>
#include <QCryptographicHash>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>

#include <algorithm>
#include <optional>

namespace pgn::mining::bench {

inline constexpr char WorkloadCpuSchema[] = "PGN_BENCHMARK_WORKLOAD_CPU_V1";
inline constexpr char WorkloadCpuResource[] = ":/frontier/benchmark/W1-cpu.json";

struct CpuWorkload {
    QString id, sha256;
    qint64 slicePositions = 0;
    QList<CpuSlice> slices;
};

// Exact comparison of two canonical decimals (no leading zeros), whatever their size.
inline int compareDecimal(const QString& a, const QString& b)
{
    if (a.size() != b.size()) return a.size() < b.size() ? -1 : 1;
    return a.compare(b);
}

inline bool canonicalDecimal(const QString& s)
{
    if (s.isEmpty() || s.size() > 40 || (s.size() > 1 && s[0] == '0')) return false;
    for (const auto c : s)
        if (c < '0' || c > '9') return false;
    return true;
}

// The digest is over the table without its "sha256" field, in compact JSON with sorted keys: QJsonDocument writes
// object keys sorted and without spaces, as the tool's json.dumps(sort_keys=True, separators=(",", ":")) does.
inline QString workloadDigest(QJsonObject table)
{
    table.remove("sha256");
    return QString::fromLatin1(
        QCryptographicHash::hash(QJsonDocument(table).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256).toHex());
}

inline std::optional<CpuWorkload> parseCpuWorkload(const QByteArray& bytes, QString* why = nullptr)
{
    auto no = [why](const QString& s) { if (why) *why = s; return std::optional<CpuWorkload>{}; };
    if (bytes.size() > 262144) return no("table too large");
    QJsonParseError e{};
    const auto doc = QJsonDocument::fromJson(bytes, &e);
    if (e.error != QJsonParseError::NoError || !doc.isObject()) return no("not a JSON object");
    const auto t = doc.object();
    static const QStringList keys{"chain_reports", "minimum_merit", "probe_schema", "schema", "sha256",
                                  "slice_positions", "slices", "workload"};
    if (t.keys() != keys) return no("unexpected fields");
    if (t.value("schema").toString() != WorkloadCpuSchema || t.value("probe_schema").toString() != CpuProbeSchema)
        return no("unknown schema");
    if (t.value("sha256").toString() != workloadDigest(t)) return no("the table's digest does not match its contents");
    CpuWorkload w;
    w.id = t.value("workload").toString();
    w.sha256 = t.value("sha256").toString();
    bool ok = false;
    w.slicePositions = t.value("slice_positions").toString().toLongLong(&ok);
    if (w.id.isEmpty() || !ok || w.slicePositions <= 0 || w.slicePositions > CpuProbeMaximum) return no("bad slice size");
    const auto slices = t.value("slices").toArray();
    if (slices.isEmpty() || slices.size() > 256) return no("bad slice count");
    for (const auto& v : slices) {
        const auto s = v.toObject();
        const auto anchor = s.value("anchor").toObject();
        CpuSlice c{s.value("start").toString(), s.value("end").toString(), {}, {}};
        for (const auto& n : s.value("counts").toArray()) c.counts.append(n.toString());
        bool anchored = false;
        for (const auto& g : s.value("gaps").toArray()) {
            const auto o = g.toObject();
            const auto gl = o.value("lower_prime").toString();
            const auto gg = o.value("gap").toInteger(-1);
            if (!canonicalDecimal(gl) || gg <= 0) return no("a slice has a malformed gap");
            anchored = anchored || (gl == anchor.value("lower_prime").toString() && gg == anchor.value("gap").toInteger(-1));
            c.gaps.append(gl + ':' + QString::number(gg));
        }
        const auto width = sliceWidth(c.start, c.end);
        const auto lower = anchor.value("lower_prime").toString();
        const auto gap = anchor.value("gap").toInteger(-1);
        if (!width || *width != w.slicePositions) return no("a slice has the wrong width");
        if (c.counts.isEmpty() || !std::all_of(c.counts.begin(), c.counts.end(), canonicalDecimal) ||
            std::all_of(c.counts.begin(), c.counts.end(), [](const QString& n) { return n == "0"; }))
            return no("a slice has no known answer");
        // The GPU-found gap must lie inside its slice and be among the gaps the CPU retained.
        if (!canonicalDecimal(lower) || gap <= 0 || compareDecimal(lower, c.start) < 0 || compareDecimal(lower, c.end) >= 0)
            return no("a slice does not contain its gap");
        if (!anchored) return no("a slice's gap is not among the CPU's gaps");
        w.slices.push_back(std::move(c));
    }
    return w;
}

inline std::optional<CpuWorkload> loadCpuWorkload(const QString& path = QString::fromLatin1(WorkloadCpuResource),
                                                  QString* why = nullptr)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        if (why) *why = "the workload table is missing";
        return std::nullopt;
    }
    return parseCpuWorkload(f.read(262145), why);
}

// The plan of one run: the first slices of the table, in order (pass n uses slice n - 1; the warm-up uses slice 0).
inline CpuPlan cpuPlan(const CpuWorkload& w, int passes = 5)
{
    CpuPlan p;
    p.passes = passes;
    p.slices = w.slices;
    return p;
}

}  // namespace pgn::mining::bench
