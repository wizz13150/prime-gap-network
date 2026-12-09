#pragma once
// Benchmark tab · comparable hardware names and the machine fingerprint (study of 9 Dec 2026, sections 3.1
// and 3.2, plan step 5).
//
// The text a system gives is not comparable ("AMD Ryzen 9 7950X 16-Core Processor", "Intel(R) Core(TM)
// i7-9700K CPU @ 3.60GHz", "NVIDIA GeForce RTX 4070 SUPER"). normalizeCpu / normalizeGpu give a vendor and a
// clean model ("amd" / "ryzen 9 7950x"); a name the rules do not know is kept, in lower case, under the
// vendor "other": it never breaks anything.
// The machine fingerprint is a SHA-256 over the chain, the miner's key, the sorted GPU UUIDs, the CPUID
// signature and the system's identifier. The UUIDs and the system identifier never leave the machine: only
// the digest is published. The miner's key is inside on purpose: nobody can copy another machine's
// fingerprint to overwrite its result, and a machine cannot be followed from one wallet to another.

#include <QByteArray>
#include <QCryptographicHash>
#include <QRegularExpression>
#include <QString>
#include <QStringList>

#include <algorithm>

namespace pgn::mining::bench {

struct HardwareName {
    QString vendor;  // "amd", "intel", "nvidia", "apple", or "other"
    QString model;   // lower case, without trademarks, core counts or clock speeds
};

namespace hardware_detail {
inline QString cleaned(QString text)
{
    text = text.toLower();
    for (const char* mark : {"(r)", "(tm)", "(c)"}) text.remove(QLatin1String(mark));
    text.remove(QChar(0x00AE)).remove(QChar(0x2122));
    static const QRegularExpression spaces(QStringLiteral("\\s+"));
    return text.replace(spaces, QStringLiteral(" ")).trimmed();
}
inline HardwareName split(const QString& text, const QStringList& vendors)
{
    for (const auto& vendor : vendors)
        if (text.startsWith(vendor + QLatin1Char(' ')))
            return {vendor, text.mid(vendor.size() + 1).trimmed()};
    return {QStringLiteral("other"), text};
}
}  // namespace hardware_detail

inline HardwareName normalizeCpu(const QString& raw)
{
    using namespace hardware_detail;
    auto text = cleaned(raw);
    static const QRegularExpression generation(QStringLiteral("^\\d+(st|nd|rd|th) gen "));
    static const QRegularExpression clock(QStringLiteral("\\s*@\\s*[\\d.]+\\s*ghz$"));
    static const QRegularExpression cores(QStringLiteral("\\s+\\d+-cores?( processor)?$"));
    static const QRegularExpression graphics(QStringLiteral("\\s+(with|w/) radeon.*$"));
    static const QRegularExpression processor(QStringLiteral("\\s+processor$"));
    static const QRegularExpression cpuWord(QStringLiteral("\\s+cpu\\b"));
    text.remove(generation).remove(clock).remove(graphics).remove(cores).remove(processor).remove(cpuWord);
    text = text.trimmed();
    if (text.isEmpty()) return {QStringLiteral("other"), QStringLiteral("unknown")};
    return split(text, {QStringLiteral("amd"), QStringLiteral("intel"), QStringLiteral("apple")});
}

inline HardwareName normalizeGpu(const QString& raw)
{
    using namespace hardware_detail;
    auto text = cleaned(raw);
    if (text.isEmpty()) return {QStringLiteral("other"), QStringLiteral("unknown")};
    auto name = split(text, {QStringLiteral("nvidia"), QStringLiteral("amd"), QStringLiteral("intel"), QStringLiteral("apple")});
    auto& m = name.model;
    static const QRegularExpression laptopGpu(QStringLiteral("\\s+laptop gpu$"));
    static const QRegularExpression trailingGpu(QStringLiteral("\\s+gpu$"));
    m.replace(laptopGpu, QStringLiteral(" laptop")).remove(trailingGpu);
    if (name.vendor == "nvidia" && m.startsWith(QLatin1String("geforce "))) m = m.mid(8);
    if (name.vendor == "amd") {
        static const QRegularExpression radeonFamily(QStringLiteral("^radeon (rx|pro|vii)\\b"));
        if (radeonFamily.match(m).hasMatch()) m = m.mid(7);
    }
    if (name.vendor == "intel") {
        static const QRegularExpression arc(QStringLiteral("^arc (.*) graphics$"));
        const auto a = arc.match(m);
        if (a.hasMatch()) m = QStringLiteral("arc ") + a.captured(1);
    }
    m = m.trimmed();
    return name;
}

// Form and power of the machine, as published.
inline QString formName(bool hasBattery, bool server)
{
    return server ? QStringLiteral("server") : hasBattery ? QStringLiteral("laptop") : QStringLiteral("desktop");
}
inline QString powerName(bool onMains, bool powerSaver)
{
    return powerSaver ? QStringLiteral("saver") : onMains ? QStringLiteral("mains") : QStringLiteral("battery");
}

inline QString machineFingerprint(const QString& genesis, const QString& minerKey, QStringList gpuUuids,
                                  const QString& cpuidSignature, const QString& systemId)
{
    for (auto& uuid : gpuUuids) uuid = uuid.trimmed().toLower();
    std::sort(gpuUuids.begin(), gpuUuids.end());
    const QString text = QStringLiteral("PGN/BENCH/MACHINE/1\n") + genesis + '\n' + minerKey + '\n' +
                         gpuUuids.join(QLatin1Char(',')) + '\n' + cpuidSignature + '\n' + systemId;
    return QString::fromLatin1(QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Sha256).toHex());
}

}  // namespace pgn::mining::bench
