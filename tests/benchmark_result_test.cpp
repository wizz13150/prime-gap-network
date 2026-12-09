// Benchmark tab · the result document and filter 1 (study of 9 Dec 2026, plan step 7): a valid document
// round-trips; a changed byte, an extra field, an oversize document, an old anchor or figures that do not
// agree with the passes are refused.

#include "mining/benchmark_result.h"

#include <QCoreApplication>

#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>

using namespace pgn::mining::bench;

namespace {
int checks = 0;
void need(bool ok, const std::string& why)
{
    ++checks;
    if (!ok) throw std::runtime_error(why);
}
const QString genesis(64, QLatin1Char('1'));
const ResultContext context{genesis, "W1", QString(64, QLatin1Char('2')), 1e9, 5000, 4800};

QJsonObject trial(const std::vector<double>& passes, const QString& verdict = "Stable")
{
    QJsonArray list;
    for (double p : passes) list.append(p);
    const double rate = median(passes);
    return {{"score", score(rate, context.referenceRate)}, {"rate", rate},
            {"mad_pct", 100 * medianAbsoluteDeviation(passes) / rate}, {"passes", list}, {"verdict", verdict}};
}

QJsonObject valid()
{
    auto gpu = trial({1.80e9, 1.84e9, 1.83e9, 1.85e9, 1.82e9});
    gpu.insert("index", 0);
    return {
        {"v", 1}, {"genesis", genesis}, {"sender_script", "0014" + QString(40, QLatin1Char('a'))},
        {"signing_address", "tpgn1qexample"}, {"device", QString(32, QLatin1Char('b'))}, {"created_ms", 1765250000000.0},
        {"nonce", QString(64, QLatin1Char('c'))},
        {"anchor", QJsonObject{{"height", 4990}, {"blockhash", QString(64, QLatin1Char('d'))}}},
        {"workload", QJsonObject{{"id", "W1"}, {"sha256", QString(64, QLatin1Char('2'))}}},
        {"engine", QJsonObject{{"image_sha256", QString(64, QLatin1Char('e'))}, {"source_manifest_sha256", QString(64, QLatin1Char('f'))},
                               {"version", "beta73"}, {"profile_k", 64}, {"arch", "sm86"}}},
        {"horizon", "1.0.0-beta73"},
        {"machine", QJsonObject{{"fingerprint", QString(64, QLatin1Char('9'))},
                                {"cpu", QJsonObject{{"vendor", "amd"}, {"model", "ryzen 9 7950x"}, {"threads", 32}}},
                                {"gpu", QJsonArray{QJsonObject{{"vendor", "nvidia"}, {"model", "rtx 3080"}, {"vram_gb", 10}}}},
                                {"ram_gb", 64},
                                {"os", QJsonObject{{"family", "windows"}, {"version", "11 26200"}, {"arch", "x64"}}},
                                {"form", "desktop"}, {"power", "mains"}}},
        {"mode", "quick"},
        {"cpu", trial({9.1e7, 9.0e7, 9.2e7, 9.05e7, 9.15e7})},
        {"gpu", QJsonArray{gpu}},
        {"answers", QString(64, QLatin1Char('7'))},
        {"flags", QJsonArray{}},
    };
}

void refused(const std::function<void(QJsonObject&)>& change, const std::string& why)
{
    auto o = valid();
    change(o);
    need(!resultError(resultCanonical(o), context).isEmpty(), why);
}
}  // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    try {
        const auto bytes = resultCanonical(valid());
        const auto error = resultError(bytes, context);
        need(error.isEmpty(), "valid document refused: " + error.toStdString());
        need(bytes.size() <= ResultMaxBytes, "a typical result fits: " + std::to_string(bytes.size()) + " bytes");
        const auto key = resultKey(valid());
        need(key.workload == "W1" && key.fingerprint == QString(64, QLatin1Char('9')) && key.owner.startsWith("0014"), "unique key");

        // A changed byte: the score no longer follows the passes, or the document is no longer canonical.
        auto changed = bytes;
        changed.replace("\"threads\":32", "\"threads\":33");
        need(resultError(changed, context).isEmpty(), "an equal-length honest change stays valid (the signature guards it)");
        changed = bytes;
        changed.replace(changed.indexOf("1840000000"), 10, "1940000000");
        need(!resultError(changed, context).isEmpty(), "a changed pass breaks the median");
        auto spaced = bytes;
        spaced.insert(1, ' ');
        need(!resultError(spaced, context).isEmpty(), "a non-canonical document is refused");

        refused([](QJsonObject& o) { o.insert("extra", 1); }, "an extra field is refused");
        refused([](QJsonObject& o) { o.insert("signing_address", QString(100, 'x')); o.insert("horizon", QString(32, 'y'));
                                     auto m = o.value("machine").toObject(); QJsonArray g;
                                     for (int i = 0; i < 16; ++i) g.append(QJsonObject{{"vendor", "nvidia"}, {"model", QString(64, 'z')}, {"vram_gb", 24}});
                                     m.insert("gpu", g); o.insert("machine", m); },
                "more than 3000 bytes is refused");
        refused([](QJsonObject& o) { o.insert("anchor", QJsonObject{{"height", 4700}, {"blockhash", QString(64, 'd')}}); }, "an anchor older than 24 hours");
        refused([](QJsonObject& o) { o.insert("anchor", QJsonObject{{"height", 5001}, {"blockhash", QString(64, 'd')}}); }, "an anchor from the future");
        refused([](QJsonObject& o) { o.insert("genesis", QString(64, '3')); }, "another chain");
        refused([](QJsonObject& o) { o.insert("workload", QJsonObject{{"id", "W2"}, {"sha256", QString(64, '2')}}); }, "an unknown workload");
        refused([](QJsonObject& o) { auto t = o.value("cpu").toObject(); t.insert("score", t.value("score").toDouble() * 2); o.insert("cpu", t); },
                "a score that is not the formula");
        refused([](QJsonObject& o) { auto t = o.value("cpu").toObject(); t.insert("mad_pct", 0.0); o.insert("cpu", t); }, "a spread that is not recomputed");
        refused([](QJsonObject& o) { o.insert("cpu", trial({1e8, 1e8})); }, "fewer than 3 passes");
        refused([](QJsonObject& o) { auto m = o.value("machine").toObject(); m.insert("power", "battery"); o.insert("machine", m); },
                "a battery result without its flag");
        refused([](QJsonObject& o) { o.insert("cpu", trial({100e6, 103.1e6, 96.9e6, 103.1e6, 96.9e6})); }, "an unstable result without its flag");
        refused([](QJsonObject& o) { o.insert("flags", QJsonArray{"unstable"}); }, "a flag the figures do not support");
        refused([](QJsonObject& o) { o.insert("hold_pct", 96); }, "holding in quick mode");
        refused([](QJsonObject& o) { auto g = trial({1.8e9, 1.8e9, 1.8e9}); g.insert("index", 1); o.insert("gpu", QJsonArray{g}); },
                "a GPU trial for a card the machine does not have");
        refused([](QJsonObject& o) { o.remove("cpu"); o.remove("gpu"); }, "no trial at all");

        // The full mode with holding, an unstable trial flagged honestly: valid.
        auto honest = valid();
        honest.insert("mode", "full");
        honest.insert("hold_pct", 96);
        honest.insert("cpu", trial({100e6, 103.1e6, 96.9e6, 103.1e6, 96.9e6}));
        honest.insert("flags", QJsonArray{"unstable"});
        need(resultError(resultCanonical(honest), context).isEmpty(),
             "an honest unstable full result: " + resultError(resultCanonical(honest), context).toStdString());
    } catch (const std::exception& error) {
        std::cerr << "FAIL benchmark result after " << checks << " checks: " << error.what() << "\n";
        return 1;
    }
    std::cout << "PASS benchmark result: " << checks << " checks\n";
    return 0;
}
