// Number Lens · the host side of the null models: what the page may ask, and the shape of each answer.
// A request that is not exactly what the page sends is refused (nothing is computed); an answer always echoes
// the page's generation and key, so a late answer can never be drawn on newer data.

#include "science/delay_nulls_json.h"
#include "science/lag_nulls_json.h"
#include "science/span_nulls_json.h"
#include "science/table_nulls_json.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <iostream>
#include <stdexcept>
#include <string>

using namespace pgn::science;

namespace {
void require(bool ok, const std::string& why)
{
    if (!ok) throw std::runtime_error(why);
}
QJsonObject parse(const char* text)
{
    return QJsonDocument::fromJson(QByteArray(text)).object();
}
bool zoneKnown(const QJsonValue& v)
{
    const auto z = v.toString();
    return z == "ordinary" || z == "worth a look" || z == "rare" || z == "check twice" || z == "not measurable";
}
}  // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    try {
        // Distribution matrix.
        const auto table = tableRequest(parse(R"({"generation":3,"key":"k1","grid":[[5,1,0],[0,4,2],[1,1,6]]})"));
        require(table.has_value(), "a table as the page sends it was refused");
        require(!tableRequest(parse(R"({"generation":3,"key":"","grid":[[5,1],[0,4]]})")), "a table without key was accepted");
        require(!tableRequest(parse(R"({"generation":"3","key":"k","grid":[[5,1],[0,4]]})")), "a text generation was accepted");
        require(!tableRequest(parse(R"({"generation":3,"key":"k","grid":[[5,1.5],[0,4]]})")), "a fractional count was accepted");
        const auto tp = tableNullPacket(*table, 99);
        require(tp.value("channel") == "nulls" && tp.value("view") == "matrix-live" && tp.value("key") == "k1" && tp.value("generation") == 3,
                "the table answer does not echo the page's request");

        // Recurrence fingerprint.
        QString mask;
        for (int i = 0; i < 64; ++i) mask += (i % 4 == 1) ? '1' : '0';
        QJsonObject lagAsk{{"generation", 4}, {"key", "k2"}, {"mask", mask}};
        const auto lag = lagRequest(lagAsk);
        require(lag.has_value() && lag->mask.size() == 64, "a fingerprint as the page sends it was refused");
        require(!lagRequest(QJsonObject{{"generation", 4}, {"key", "k"}, {"mask", "0120"}}), "a mask with other characters was accepted");
        require(!lagRequest(QJsonObject{{"generation", 4}, {"key", "k"}, {"mask", QString(5000, '1')}}), "an oversized mask was accepted");
        const auto lp = lagNullPacket(*lag, 99);
        const auto lags = lp.value("lags").toArray();
        require(lp.value("view") == "fingerprint-live" && lp.value("key") == "k2" && lags.size() == 32, "the fingerprint answer has the wrong shape");
        require(lags[3].toObject().value("k") == 4 && zoneKnown(lags[3].toObject().value("adjusted_zone")) &&
                    lags[3].toObject().value("adjusted_sigmas").toDouble() > 3,
                "period 4 not found in the fingerprint answer");

        // Disclosure span.
        const auto span = spanRequest(parse(R"({"generation":5,"key":"k3","cells":"10000","covered":"200","largest":"9800","breaks":"1"})"));
        require(span.has_value(), "a span as the page sends it was refused");
        require(!spanRequest(parse(R"({"generation":5,"key":"k","cells":"100","covered":"200","largest":"0","breaks":"0"})")), "more covered than the span was accepted");
        require(!spanRequest(parse(R"({"generation":5,"key":"k","cells":"10000","covered":"200","largest":"-1","breaks":"0"})")), "a negative break was accepted");
        require(!spanRequest(parse(R"({"generation":5,"key":"k","cells":10000,"covered":"200","largest":"0","breaks":"0"})")), "a number instead of text was accepted");
        require(!spanRequest(parse(R"({"generation":5,"key":"k","cells":"1000000000","covered":"300000","largest":"0","breaks":"0"})")),
                "more covered ticket widths than the work budget was accepted");
        const auto sp = spanNullPacket(*span, 199);
        require(sp.value("view") == "disclosure-span" && sp.value("key") == "k3" && sp.value("worlds") == 199 &&
                    zoneKnown(sp.value("largest").toObject().value("adjusted_zone")) &&
                    sp.value("largest").toObject().value("adjusted_sigmas").toDouble() > 2,
                "the span answer has the wrong shape or missed two clustered blocks");

        // Disclosure delays.
        QJsonArray rows;
        for (int i = 0; i < 60000; ++i) {  // more reports than a message of the page can name
            const int h = i / 500;
            rows.append(QJsonObject{{"registered", h}, {"settled", h + h / 10 + (h % 3)}});
        }
        rows.append(QJsonObject{{"registered", 5}, {"settled", QJsonValue()}});  // still under audit
        rows.append(QJsonObject{{"registered", 5}, {"settled", 4}});
        const auto delay = delayRequest(QJsonObject{{"generation", 6}, {"key", "k4"}});
        require(delay.has_value(), "delays as the page asks for them were refused");
        require(!delayRequest(QJsonObject{{"key", "k"}}) && !delayRequest(QJsonObject{{"generation", 6}}), "a request without its reading or its key was accepted");
        const auto delays = settledDelays(QJsonObject{{"rows", rows}});
        require(delays.size() == 60000 && delays.back() == std::pair<std::int64_t, std::int64_t>(119, 13), "the settled reports are not all read, or a report under audit is");
        const auto dp = delayNullPacket(*delay, delays, 199);
        require(dp.value("reports") == 60000, "the delays of a long chain are cut");
        require(dp.value("view") == "delays" && dp.value("key") == "k4" && dp.value("blocks") == 120 &&
                    dp.value("drift").toObject().value("adjusted_sigmas").toDouble() > 2 && zoneKnown(dp.value("clustering").toObject().value("adjusted_zone")),
                "the delays answer has the wrong shape or missed a slow drift");
    } catch (const std::exception& failure) {
        std::cerr << "FAIL null bridge: " << failure.what() << "\n";
        return 1;
    }
    std::cout << "PASS null bridge: only the page's own requests are computed, every answer echoes generation and key\n";
    return 0;
}
