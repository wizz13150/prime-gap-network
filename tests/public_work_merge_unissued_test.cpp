// Only a node that issues tickets lists the next unissued ones: the merged work page keeps that list
// even when the first node read does not issue tickets (Robert, 8 December 2026).
#include "wallet/public_work_merge.h"
#include "wallet/public_work_snapshot.h"

#include <QCoreApplication>
#include <iostream>
#include <stdexcept>

namespace {
QJsonObject page(const QJsonValue& unissued = {})
{
    QJsonObject state{{"bestblockhash", QString(64, 'b')}, {"height", 7}, {"active_lease_count", 0}, {"leases", QJsonArray{}}};
    if (!unissued.isNull()) state.insert("next_unissued_tickets", unissued);
    return {{"state", state}, {"reports", QJsonArray{}}, {"audits", QJsonArray{}}};
}

pgn::wallet::PublicWorkSource source(const QJsonValue& unissued = {})
{
    pgn::wallet::PublicWorkSource result;
    result.append(page(unissued));
    return result;
}

QJsonValue merged(const QList<pgn::wallet::PublicWorkSource>& sources)
{
    return pgn::wallet::PublicWorkMerge(sources).page(0, 100, {}).value("state").toObject().value("next_unissued_tickets");
}
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    int checks = 0;
    const auto require = [&](bool yes) { ++checks; if (!yes) throw std::runtime_error("unissued merge check " + std::to_string(checks)); };
    const QJsonArray issuer{"5", "8", "12"};
    require(merged({source(issuer)}) == QJsonValue(issuer));
    require(merged({source(), source(issuer)}) == QJsonValue(issuer));
    require(merged({source(QJsonArray{"9"}), source(issuer)}) == QJsonValue(QJsonArray{"9"}));
    require(merged({source(), source()}).isUndefined());
    {
        // The card that holds an open ticket is told by any node that names it, in whatever order they answer.
        const auto open = [&](bool named) {
            auto view = page();
            auto state = view.value("state").toObject();
            QJsonObject lease{{"request", QString(64, 'a')}, {"source", "gateway_pending"}, {"state", "assigned"}, {"miner_script", "m"}};
            if (named) lease.insert("worker", 33);
            state["active_lease_count"] = 1;
            state["leases"] = QJsonArray{lease};
            view["state"] = state;
            pgn::wallet::PublicWorkSource one;
            one.append(view);
            return one;
        };
        const auto card = [&](const QList<pgn::wallet::PublicWorkSource>& sources) {
            const auto leases = pgn::wallet::PublicWorkMerge(sources).page(0, 100, {}).value("state").toObject().value("leases").toArray();
            require(leases.size() == 1);
            return leases[0].toObject().value("worker");
        };
        require(card({open(false), open(true)}) == 33 && card({open(true), open(false)}) == 33);
        require(card({open(false), open(false)}).isUndefined());
    }
    {
        const QString genesis(64,'c');
        const auto peer = [&](char key, int ordinary, int added) {
            auto view = page();
            const QString request(64,key);
            auto state = view.value("state").toObject();
            state["genesis"] = genesis;
            state["active_lease_count"] = 1;
            state["leases"] = QJsonArray{QJsonObject{{"request",request},{"source","gateway_pending"}}};
            view["state"] = state;
            view["schema"] = "PGN_WORK_VIEW_V1";
            view["kind"] = "tickets";
            view["offset"] = 0;
            view["limit"] = 100;
            view["reports"] = QJsonArray{QJsonObject{{"request_id",request},{"report_root",QString(64,'e')},
                {"source","gateway_pending"},{"scientific_accepted",false},{"ordinary",QString(ordinary,'x')},
                {"rosette_preview",QJsonObject{{"sample",QString(added,'y')}}}}};
            require(pgn::wallet::validatePublicWorkSnapshot(view,genesis,"tickets",0,100).isEmpty());
            pgn::wallet::PublicWorkSource one;
            one.append(view);
            return one;
        };
        const auto check = [&](int ordinary, int added, bool keep, bool valid) {
            const pgn::wallet::PublicWorkMerge joined({peer('1',ordinary,added),peer('2',ordinary,added)});
            const auto view = joined.page(0,100,{});
            require(pgn::wallet::validatePublicWorkSnapshot(view,genesis,"tickets",0,100).isEmpty() == valid);
            const auto reports = view.value("reports").toArray();
            require(reports.size() == 2);
            for (const auto& value : reports) {
                require(value.toObject().value("ordinary").toString().size() == ordinary);
                require(value.toObject().contains("rosette_preview") == keep);
            }
        };
        check(10,100,true,true);
        check(10,35000,false,true);
        check(250000,20000,false,true);
        check(270000,100,false,false);
    }
    auto backlog = page();
    auto state = backlog["state"].toObject();
    QJsonArray live;
    for (int i = 1; i <= 100; ++i) {
        live.append(QJsonObject{{"source","gateway_pending"},
            {"request",QString::number(i,16).rightJustified(64,'0')},{"reported_time",i}});
    }
    state["leases"] = live;
    state["active_lease_count"] = 15000;
    backlog["state"] = state;
    pgn::wallet::PublicWorkSource initial, explicitPage;
    require(!initial.append(backlog, true));
    require(explicitPage.append(backlog)); // explicit navigation still resolves the overlap
    const pgn::wallet::PublicWorkMerge latest({initial, initial});
    require(latest.partial());
    auto first = latest.page(0, 100, {}).value("state").toObject();
    require(!first.contains("active_lease_count") && first.value("ticket_count_minimum") == 15000);
    require(first["leases"].toArray().size() == 100);
    require(first["leases"].toArray().first().toObject()["reported_time"] == 100);
    // One list by issue hour, newest first: a colour or a late report never moves a ticket (Alex, 17 and 20 Dec 2026).
    {
        auto mixed = page(); auto mixedState = mixed["state"].toObject(); QJsonArray rows;
        const auto add = [&](int id, const char* work, qint64 issued, qint64 reported) {
            QJsonObject lease{{"source","gateway_pending"},{"request",QString::number(id,16).rightJustified(64,'0')},{"state",work}};
            if (issued) lease.insert("issued_time",issued);
            if (reported) { lease.insert("reported_time",reported); lease.insert("report_root",QString(64,'d')); }
            rows.append(lease);
        };
        add(1,"report_submitted",1812,1823); add(2,"report_submitted",1814,1822); add(3,"assigned",1813,0);
        add(4,"audits_passed",1810,1821); add(5,"report_submitted",0,1811);
        mixedState["leases"] = rows; mixedState["active_lease_count"] = 5; mixed["state"] = mixedState;
        pgn::wallet::PublicWorkSource one; one.append(mixed);
        for (const auto& sources : {QList<pgn::wallet::PublicWorkSource>{one}, QList<pgn::wallet::PublicWorkSource>{one, one}}) {
            QString order;
            for (const auto& lease : pgn::wallet::PublicWorkMerge(sources).page(0,100,{}).value("state").toObject().value("leases").toArray())
                order += lease.toObject().value("request").toString().right(1);
            require(order == "23154");
        }
    }
    // Reception and inclusion can race on two Full Nodes. Both rows can have zero jobs.
    const auto member = [](bool included) {
        const QString request(64, 'b'), owner(44, 'c'), root(64, 'd');
        QJsonObject lease{{"request",request}, {"source","gateway_pending"}, {"miner_script", owner},
                          {"report_root",root}, {"issued_time",100}, {"deadline_time",3700},
                          {"deadline_clock","issuer_time"}, {"issued_time_source","issuer_wall"},
                          {"compute_deadline_source","issuer_hour"}};
        if (included) lease.insert("ticket_in_block", true);
        else lease.insert("report_staged", true);
        QJsonObject report{{"request_id",request}, {"miner_script",owner}, {"report_root",root},
                           {"scientific_accepted",false}, {"source","gateway_pending"}};
        QJsonObject response{{"state",QJsonObject{{"leases",QJsonArray{lease}},{"active_lease_count",1}}},
                             {"reports",QJsonArray{report}},{"audits",QJsonArray{}}};
        if (included) response["audits"]=QJsonArray{QJsonObject{{"request_id",request},{"jobs",QJsonArray{}}}};
        pgn::wallet::PublicWorkSource result;
        result.append(response);
        return result;
    };
    for (bool included : {false,true}) {
        pgn::wallet::PublicWorkMerge combined({member(included), member(!included)});
        const auto result = combined.page(0,100,{});
        const auto rows = result["state"].toObject()["leases"].toArray();
        require(rows.size()==1 && rows.first().toObject()["ticket_in_block"].toBool());
        require(result["audits"].toArray().size()==1);
    }
    // A held row uses the physical ID. A submitted member uses the owner's key.
    const auto signedRow = [](QString physical, bool received, int hour, QString actor) {
        const QString request = received ? QString(64, 'b') : physical;
        const QString root(64,'d');
        QJsonObject lease{{"request",request}, {"source","gateway_pending"}, {"miner_script",actor},
                          {"start","100"},{"end","110"},{"issued_time",hour},{"deadline_time",hour+3600},
                          {"deadline_clock","issuer_time"}, {"issued_time_source","issuer_wall"},
                          {"compute_deadline_source","issuer_hour"},
                          {"state",received ? "report_submitted":"assigned"}};
        QJsonArray reports;
        if (received) {
            lease["ticket_request"]=physical;
            lease["report_root"]=root;
            lease["report_staged"]=true;
            lease["reported_time"]=hour+17;
            reports.append(QJsonObject{{"request_id",request},{"report_root",root},{"miner_script",actor},
                                        {"scientific_accepted",false},{"source","gateway_pending"}});
        }
        pgn::wallet::PublicWorkSource result;
        result.append(QJsonObject{{"state",QJsonObject{{"leases",QJsonArray{lease}},{"active_lease_count",1}}},
                                     {"reports",reports},{"audits",QJsonArray{}}});
        return result;
    };
    const QString physical(64,'a'), owner(44,'f');
    const auto placed = signedRow(physical,true,100,owner);
    const auto held = signedRow(physical,false,100,owner);
    const auto next = signedRow(QString(64,'e'),false,120,owner);
    const auto combinedRows = [](const QList<pgn::wallet::PublicWorkSource>& sources) {
        const auto page=pgn::wallet::PublicWorkMerge(sources).page(0,100,{});
        return page["state"].toObject()["leases"].toArray();
    };
    for (bool reverse : {true,false}) {
        const auto merged=combinedRows(reverse ? QList{placed,held,next} : QList{next,held,placed});
        require(merged.size()==2);
        require(merged.first().toObject()["state"]=="assigned");
        require(merged.last().toObject()["report_staged"].toBool());
    }
    // Same physical request alone cannot erase a later lease or someone else's assignment.
    require(combinedRows({placed,signedRow(physical,false,3701,owner)}).size()==2);
    require(combinedRows({placed,signedRow(physical,false,100,QString(44,'e'))}).size()==2);
    // RT: ticket 101 moves from first (assigned) to last (submitted)
    // at a fixed chain tip. The head and count alone cannot detect this.
    const auto window = [](int offset, const QString& revision, bool moved = false) {
        QJsonArray rows,reports;
        for (int i = offset; i < std::min(offset + 100,101); ++i) {
            const auto number = moved ? (i == 100 ? 101 : 100 - i) : 101 - i;
            const auto physical=QString::number(number,16).rightJustified(64,'0');
            const auto actor=QString("0014")+QString::number(number,16).rightJustified(40,'0');
            QJsonObject lease{{"request",physical},{"state","assigned"},{"ticket_number",QString::number(number)},
                              {"miner_script",actor},{"source","gateway_pending"},{"issued_time",number}};
            if (moved && number==101) {
                lease.insert("ticket_request",physical);
                lease.insert("request",QString(64,'d'));
                lease.insert("report_staged",true);
                lease.insert("report_root",QString(64,'f'));
                lease.insert("state","report_submitted");
                lease.insert("reported_time",110);
                reports.append(QJsonObject{{"request_id",lease.value("request")},{"miner_script",actor},
                                           {"report_root",lease.value("report_root")},
                                           {"source","gateway_pending"},{"scientific_accepted",false}});
            }
            rows.append(lease);
        }
        QJsonObject state{{"genesis",QString(64,'c')},{"bestblockhash",QString(64,'b')},{"height",7},
                          {"active_lease_count",101},{"leases",rows}};
        if (!revision.isEmpty()) state.insert("ticket_page_revision", revision);
        return QJsonObject{{"schema","PGN_WORK_VIEW_V1"},{"kind","tickets"},{"offset",offset},{"limit",100},
                           {"state",state},{"reports",reports},{"audits",QJsonArray{}}};
    };
    const QString a(64,'a'), b(64,'b');
    const auto valid = [&](const QString& revision) {
        return pgn::wallet::validatePublicWorkSnapshot(window(0,revision),QString(64,'c'),"tickets",0,100).isEmpty();
    };
    pgn::wallet::PublicWorkSource drift;
    require(drift.append(window(0,a)));
    require(!drift.append(window(100,b,true)));
    require(drift.pending.size()==100 && drift.received==100);
    require(valid(a) && valid({}) && !valid(QString(63,'a')) && !valid(QString(64,'F')));
    // Keep the new checks buildable against the prior client as a negative control.
    const auto unchanged = [](const auto& peer,const QJsonObject& response) {
        if constexpr (requires { peer.sameRevision(response); }) return peer.sameRevision(response);
        return true;
    };
    require(!unchanged(drift,window(100,a)));
    pgn::wallet::PublicWorkSource initialOnly;
    require(!initialOnly.append(window(0,a),true) && initialOnly.pendingPrefixOnly && initialOnly.received==100);
    require(!unchanged(initialOnly,window(100,{})) && !unchanged(initialOnly,window(100,b)));
    require(unchanged(initialOnly,window(100,a)));
    const auto complete = [&](const QString& revision, bool moved = false) {
        pgn::wallet::PublicWorkSource result;
        require(result.append(window(0,revision,moved)));
        require(!result.append(window(100,revision,moved)) && result.pending.size()==101);
        return result;
    };
    const auto original=complete(a), legacy=complete({});
    const auto revisionOf=[](const pgn::wallet::PublicWorkMerge& merge,int offset) {
        return merge.page(offset,100,{}).value("state").toObject().value("ticket_page_revision").toString();
    };
    require(revisionOf(pgn::wallet::PublicWorkMerge({legacy}),0).isEmpty());
    const pgn::wallet::PublicWorkMerge stable({next,original}), changed({next,complete(b,true)});
    const auto token=revisionOf(stable,0);
    require(token.size()==64 && token==revisionOf(stable,100) && token!=revisionOf(changed,100));
    require(revisionOf(pgn::wallet::PublicWorkMerge({original,legacy}),0)!=
            revisionOf(pgn::wallet::PublicWorkMerge({original,complete({},true)}),0));
    // The other miner's higher-priority ticket and all 101 local tickets
    // survive once across the boundary of the two stable merged pages.
    for (const auto* snapshot : {&stable,&changed}) {
        QSet<QString> keys;
        for (int offset : {0,100}) {
            const auto leases=snapshot->page(offset,100,{}).value("state").toObject().value("leases").toArray();
            require(leases.size()==(offset ? 2 : 100));
            if (!offset) require(leases.first().toObject().value("request")==QString(64,'e'));
            for (const auto& row : leases) {
                const auto lease=row.toObject();
                keys.insert(lease.value("ticket_request").toString(lease.value("request").toString()));
            }
        }
        require(keys.size()==102);
    }
    std::cout << "PASS " << checks << " unissued ticket merge checks\n";
}
