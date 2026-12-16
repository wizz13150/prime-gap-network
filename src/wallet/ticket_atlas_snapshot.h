#pragma once
#include <QJsonObject>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSet>
#include <boost/multiprecision/cpp_int.hpp>
#include <array>
#include <functional>
#include <stdexcept>
#include <utility>

namespace pgn::wallet {
using AtlasInteger=boost::multiprecision::cpp_int;
inline AtlasInteger atlasInteger(const QJsonValue& value){
    static const QRegularExpression decimal("^(0|[1-9][0-9]{0,159})$");
    if(!value.isString()||!decimal.match(value.toString()).hasMatch())throw std::invalid_argument("Exact atlas integer required");
    return AtlasInteger(value.toString().toStdString());
}
inline constexpr std::array<const char*,5> AtlasStates{"assigned","pending_audits","audits_assigned","audits_passed","audit_failed"};
inline QString validateTicketAtlas(const QJsonObject& view,const QString& genesis,const QString& start,const QString& end,int bins){
    try{
        static const QRegularExpression hash("^[0-9a-f]{64}$"),script("^[0-9a-f]+$");
        const auto count=[](const QJsonValue& value){const auto n=value.toInteger(-1);if(!value.isDouble()||n<0||n>2147483647||value.toDouble()!=double(n))throw std::invalid_argument("Invalid atlas counter");return n;};
        if(view.value("schema")!="PGN_TICKET_ATLAS_V1"||view.value("genesis")!=genesis||!hash.match(genesis).hasMatch()||genesis==QString(64,'0')||!hash.match(view.value("bestblockhash").toString()).hasMatch()||view.value("bestblockhash")==QString(64,'0')||!view.value("current_assignments_complete").isBool()||!view.value("current_assignments_complete").toBool())return "Atlas chain or completeness unavailable";
        count(view.value("height"));
        if(view.contains("overlapping_assignments"))count(view.value("overlapping_assignments"));
        const AtlasInteger origin=atlasInteger(view.value("range_origin")),limit=atlasInteger(view.value("range_limit")),width=atlasInteger(view.value("ticket_width"));
        const AtlasInteger first=atlasInteger(view.value("start")),last=atlasInteger(view.value("end")),span=last-first;
        if(width<=0||origin>=limit||first<origin||last>limit||first>=last||bins<1||bins>512)return "Invalid atlas domain";
        if((start.isEmpty()&&(first!=origin||last!=limit))||(!start.isEmpty()&&(view.value("start")!=start||view.value("end")!=end)))return "Atlas viewport changed";
        const auto all=count(view.value("tracked_assignments")),visible=count(view.value("visible_assignments"));if(visible>all)return "Atlas count exceeds schedule";
        const auto rows=view.value("details").toArray(),blocks=view.value("bins").toArray();const int expected=span<bins?span.convert_to<int>():bins;
        if(!view.value("details").isArray()||!view.value("bins").isArray()||blocks.isEmpty()||blocks.size()>expected||rows.size()!=std::min<qint64>(visible,100)||!view.value("details_truncated").isBool()||view.value("details_truncated").toBool()!=(visible>100))return "Atlas display budget or detail count invalid";
        std::array<AtlasInteger,5> sums{};AtlasInteger previous=first;
        for(qsizetype i=0;i<blocks.size();++i){
            const auto block=blocks[i].toObject();const AtlasInteger a=atlasInteger(block.value("start")),b=atlasInteger(block.value("end"));
            // Linear and per-bit views share the same invariant: bounded,
            // adjacent exact integer cells covering the requested viewport.
            if(a!=previous||a>=b||b>last)return "Atlas bins do not partition viewport";
            previous=b;AtlasInteger used{};const auto stages=block.value("stages").toObject();
            if(stages.size()!=5)return "Atlas stage set invalid";
            for(size_t s=0;s<5;++s){const auto amount=stages.value(AtlasStates[s]).toObject();const AtlasInteger positions=atlasInteger(amount.value("positions"));const auto n=count(amount.value("tickets"));if(n>visible||(n==0)!=(positions==0)||positions<n)return "Atlas bin count invalid";used+=positions;sums[s]+=positions;}
            if(used>b-a)return "Overlapping atlas occupancy";
        }
        if(previous!=last)return "Atlas bins do not cover viewport";
        const auto totals=view.value("totals").toObject();if(totals.size()!=5)return "Atlas total stages invalid";qint64 counted{};
        for(size_t s=0;s<5;++s){const auto amount=totals.value(AtlasStates[s]).toObject();const auto n=count(amount.value("tickets"));counted+=n;if(n>visible||atlasInteger(amount.value("positions"))!=sums[s])return "Atlas totals mismatch";}
        if(counted!=visible)return "Atlas visible count mismatch";
        QSet<QString> ids;AtlasInteger prior{};bool havePrior=false;
        for(const auto& entry:rows){const auto row=entry.toObject();const auto id=row.value("request").toString();const AtlasInteger a=atlasInteger(row.value("start")),b=atlasInteger(row.value("end")),number=atlasInteger(row.value("ticket_number"));const auto state=row.value("stage").toString();
            bool known=false;for(const auto* name:AtlasStates)known|=state==name;
            if(!hash.match(id).hasMatch()||id==QString(64,'0')||ids.contains(id)||!known)return "Atlas detail identity or stage invalid";
            if(row.contains("audit_request")){
                const auto key=row.value("audit_request").toString();
                if(state!="audits_passed"||key.size()!=64||!hash.match(key).hasMatch()||key==QString(64,'0')||
                   key==id||ids.contains(key))return "Atlas audit identity invalid";
                ids.insert(key);
            }
            const auto owner=row.value("miner_script").toString();
            if(owner.size()<2||owner.size()>8192||(owner.size()&1)||!script.match(owner).hasMatch())return "Atlas signing script invalid";
            if(a<origin||b>limit||a>=b||a>=last||b<=first||(havePrior&&a<prior))return "Atlas detail interval invalid";
            if(number!=(a-origin)/width+1)return "Atlas ticket number invalid";
            ids.insert(id);prior=b;havePrior=true;
        }
        if(QJsonDocument(view).toJson(QJsonDocument::Compact).size()>524288)return "Atlas byte budget exceeded";
        return {};
    }catch(const std::exception&){return "Atlas exact geometry or counter invalid";}
}

// Only the table, its markers and exact lookup use the owner-specific key.
// Keep the V1 response unchanged for other readers and older Core versions.
inline QJsonArray atlasDisplayDetails(const QJsonObject& atlas){
    auto rows=atlas.value("details").toArray();
    for(qsizetype i=0;i<rows.size();++i){
        auto row=rows.at(i).toObject();
        if(!row.contains("audit_request"))continue;
        row.insert("ticket_request",row.value("request"));
        row.insert("request",row.take("audit_request"));
        rows.replace(i,row);
    }
    return rows;
}

using TicketAtlasReply = std::function<void(QJsonObject, QString)>;

template <typename ReadAtlas, typename ReadDetails>
void readTicketNumberFromAtlas(const QString& number, QJsonObject cachedDomain, ReadAtlas readAtlas,
                               ReadDetails readDetails, TicketAtlasReply consume,
                               std::function<void(QJsonObject)> summary)
{
    static const QRegularExpression decimal(QStringLiteral("\\A[1-9][0-9]{0,79}\\z"));
    if (!decimal.match(number).hasMatch()) {
        consume({}, QStringLiteral("Enter a ticket number greater than zero in decimal"));
        return;
    }
    auto search = [number, readAtlas, readDetails, consume = std::move(consume), summary = std::move(summary)]
                  (QJsonObject domain, QString error) mutable {
        if (!error.isEmpty()) { consume({}, error); return; }
        QString start, end;
        try {
            const auto origin = atlasInteger(domain.value("range_origin"));
            const auto limit = atlasInteger(domain.value("range_limit"));
            const auto width = atlasInteger(domain.value("ticket_width"));
            const AtlasInteger first = origin + (atlasInteger(QJsonValue(number)) - 1) * width;
            if (width <= 0 || first < origin || first >= limit) {
                consume({}, QStringLiteral("Ticket number is outside this network’s search domain"));
                return;
            }
            const AtlasInteger last = first + width;
            start = QString::fromStdString(first.str());
            end = QString::fromStdString((last < limit ? last : limit).str());
        } catch (const std::exception&) {
            consume({}, QStringLiteral("The ticket domain is invalid"));
            return;
        }
        readAtlas(start, end, 1, [number, readDetails, consume = std::move(consume), summary = std::move(summary)]
                                (QJsonObject atlas, QString error) mutable {
            if (!error.isEmpty()) { consume({}, error); return; }
            const auto rows = atlasDisplayDetails(atlas);
            const auto genesis = atlas.value("genesis");
            const auto head = atlas.value("bestblockhash");
            const auto height = atlas.value("height");
            if (rows.isEmpty() && !atlas.value("details_truncated").toBool()) {
                consume({{"genesis", genesis}, {"bestblockhash", head}, {"height", height},
                         {"leases", QJsonArray{}}, {"reports", QJsonArray{}}, {"audits", QJsonArray{}}}, {});
                return;
            }
            const auto row = rows.size() == 1 ? rows.first().toObject() : QJsonObject{};
            if (row.value("ticket_number") != number) {
                consume({}, QStringLiteral("The network returned a different ticket"));
                return;
            }
            if (summary) summary({{"genesis", genesis}, {"bestblockhash", head}, {"height", height},
                                  {"leases", rows}, {"ticket_search_summary", true}});
            readDetails(row.value("request").toString(), [number, genesis, head, height, row, consume = std::move(consume)]
                        (QJsonObject state, QString error) {
                const auto leases = state.value("leases").toArray();
                if (error.isEmpty() && (state.value("genesis") != genesis || state.value("bestblockhash") != head ||
                    state.value("height") != height || leases.size() != 1 ||
                    leases.first().toObject().value("ticket_number") != number)) {
                    error = QStringLiteral("Ticket changed while searching");
                }
                const auto lease = leases.isEmpty() ? QJsonObject{} : leases.first().toObject();
                if (error.isEmpty() && row.contains("ticket_request") &&
                    (lease.value("request") != row.value("request") ||
                     lease.value("ticket_request") != row.value("ticket_request") ||
                     lease.value("miner_script") != row.value("miner_script"))) {
                    error = QStringLiteral("Ticket changed while searching");
                }
                consume(error.isEmpty() ? state : QJsonObject{}, error);
            });
        });
    };
    if (cachedDomain.isEmpty()) readAtlas({}, {}, 1, std::move(search));
    else search(std::move(cachedDomain), {});
}
}
