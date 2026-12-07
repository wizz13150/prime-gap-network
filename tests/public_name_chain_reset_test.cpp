// A confirmed public name must come back by itself after the chain is rebuilt
// on the same genesis (7 Dec 2026): nobody's name was shown any more, and a
// running Horizon never looked again. Its failures reach the flight log once.
#include "app/horizon_light_public_name.h"
#include "app/horizon_public_name_log.h"
#include "diagnostics/flight_recorder.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QTemporaryDir>
#include <climits>
#include <iostream>

using namespace pgn;
static int checks{};
static void need(bool ok, const char* what) { if (!ok) { std::cerr << "FAIL " << what << '\n'; std::exit(1); } ++checks; }
static void spin(int milliseconds) {
    QElapsedTimer clock; clock.start();
    while (clock.elapsed() < milliseconds) QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
}

// The Work service of a Light Miner, in front of a Core that, like the real one,
// reports its height with each name lookup and admits a name only while its
// anchor block belongs to the active chain.
struct Network {
    QString genesis = QString(64, 'a'), wallet = "0014" + QString(40, 'b'), address = "tpgn1example";
    QString state = "unlinked", certificate, shown;
    int height = 86, common = INT_MAX, submits{}, refused{}, signatures{};
    bool unavailable{};
    QChar branch = '0';
    QByteArray submitted;

    QString blockAt(int at) const {
        if (at == 0) return genesis;
        return QString::number(at).rightJustified(63, '0') + (at <= common ? QChar('0') : branch);
    }
    // Same genesis, blocks above `keep` replaced, every admitted name forgotten.
    void rebuild(int newHeight, int keep) {
        common = keep; branch = QChar(branch.unicode() + 1); height = newHeight;
        state = "unlinked"; certificate.clear(); shown.clear();
    }
    void rpc(QString method, QJsonArray args, std::function<void(QJsonValue, QString)> done) {
        if (method == "getsocialdisplaylinks") {
            QJsonObject row{{"social_script", wallet}, {"complete", true}, {"state", state}};
            if (state != "unlinked") row.insert("certificate_id", certificate);
            if (state == "linked") row.insert("display_name", shown);
            done(QJsonObject{{"schema", "PGN_SOCIAL_CURRENT_DISPLAY_1"}, {"genesis", genesis},
                {"bestblockhash", blockAt(height)}, {"height", height}, {"current_display_only", true},
                {"permissions_granted", false}, {"results", QJsonArray{row}}}, {});
        } else if (method == "getblockhash") {
            const auto at = args.at(0).toInt(-1);
            if (at >= 0 && at <= height) done(blockAt(at), {});
            else done({}, "Block height out of range");
        } else if (method == "getpgnparticipants") {
            if (unavailable) { done({}, "Verified Gold Social connection is unavailable"); return; }
            done(QJsonObject{{"genesis", genesis}, {"bestblockhash", blockAt(height)}, {"height", height},
                {"participants", QJsonArray{}}}, {});
        } else if (method == "submitsocialdisplaylink") {
            ++submits;
            submitted = args.at(0).toString().toUtf8();
            social::NameLinkPacket packet;
            need(social::decodeNameLinkPacket(submitted, genesis, packet).isEmpty(), "a valid certificate");
            const auto at = packet.statement["anchor_height"].toInt(-1);
            const auto label = social::nameOpeningLabel(packet.statement, args.at(1).toObject());
            if (at < 0 || at > height || blockAt(at) != packet.statement["anchor_hash"].toString() || label.isEmpty()) {
                ++refused;
                done(QJsonObject{{"schema", "PGN_SOCIAL_DISPLAY_SUBMIT_2"}, {"genesis", genesis}, {"event_id", packet.id},
                    {"permissions_granted", false}, {"state", "rejected"}, {"reason", "Consent anchor is not canonical"}}, {});
                return;
            }
            state = "linked"; certificate = packet.id; shown = label;
            done(QJsonObject{{"schema", "PGN_SOCIAL_DISPLAY_SUBMIT_2"}, {"genesis", genesis}, {"event_id", packet.id},
                {"permissions_granted", false}, {"state", "accepted_local"}}, {});
        } else {
            done({}, "Unsupported Gold Social operation");
        }
    }
    std::unique_ptr<app::LightPublicName> publisher(const QString& recovery, qint64 recheck = 600000) {
        auto name = std::make_unique<app::LightPublicName>(
            [this](QString method, QJsonArray args, auto done) { rpc(method, args, std::move(done)); },
            [this](const QString& method, const QJsonArray& args, auto done) {
                if (method == "socialIdentity") { done(QJsonObject{{"address", address}, {"script", wallet}}, {}); return; }
                need(method == "signPublicName" && args.at(0) == wallet, "protected name signature only");
                ++signatures;
                done(QJsonObject{{"signature", args.at(1) == "operator" ? "b3BlcmF0b3I=" : "c29jaWFs"}}, {});
            }, app::LightPublicName::SignProfile{}, social::Identity{genesis, wallet}, recovery, nullptr);
        name->recheckAfterMs = recheck;
        return name;
    }
    int anchorHeight() const {
        social::NameLinkPacket packet;
        return social::decodeNameLinkPacket(submitted, genesis, packet).isEmpty() ? packet.statement["anchor_height"].toInt(-1) : -1;
    }
    bool anchoredOnActiveChain() const {
        social::NameLinkPacket packet;
        return social::decodeNameLinkPacket(submitted, genesis, packet).isEmpty() &&
               packet.statement["anchor_hash"].toString() == blockAt(packet.statement["anchor_height"].toInt(-1));
    }
};

int main(int argc, char** argv) {
    QCoreApplication application(argc, argv);
    QTemporaryDir root;
    need(root.isValid(), "isolated directory");
    {
        // Horizon keeps running while the network rebuilds a shorter chain.
        Network n;
        auto name = n.publisher(root.path() + "/running.json", 300);
        name->ensure("Robert"); spin(200);
        need(n.submits == 1 && n.shown == "Robert" && n.anchorHeight() == 80, "the confirmed name is published");
        n.rebuild(40, 20);
        name->ensure("Robert"); spin(60);
        need(n.submits == 1, "a shown name is trusted for a while, without network work");
        spin(300);
        name->ensure("Robert"); spin(300);
        need(n.submits == 2 && n.refused == 0 && n.shown == "Robert", "the name is published again with no action");
        need(n.anchorHeight() == 34 && n.anchoredOnActiveChain() && n.signatures == 4,
             "the new consent rests on the rebuilt chain");
    }
    {
        // Horizon was closed during the rebuild: the saved consent rests on a
        // block height the new chain has not reached yet.
        Network n;
        const auto path = root.path() + "/restart.json";
        { auto name = n.publisher(path); name->ensure("Robert"); spin(200); }
        need(n.submits == 1 && n.anchorHeight() == 80, "first publication");
        n.rebuild(40, 20);
        auto name = n.publisher(path);
        QString last;
        name->changed = [&](QString state, QString) { last = state; };
        name->ensure("Robert"); spin(300);
        need(n.submits == 2 && n.refused == 0 && n.shown == "Robert" && n.anchoredOnActiveChain() && last == "active",
             "a restart after the rebuild publishes the name again");
    }
    {
        // The rebuild kept the anchor block: the same signed consent is enough.
        Network n;
        const auto path = root.path() + "/kept.json";
        { auto name = n.publisher(path); name->ensure("Robert"); spin(200); }
        const auto first = n.submitted;
        n.rebuild(120, 100);
        auto name = n.publisher(path); name->ensure("Robert"); spin(300);
        need(n.submits == 2 && n.submitted == first && n.signatures == 2 && n.shown == "Robert",
             "a consent still on the active chain is sent again unchanged");
    }
    {
        // Each retry that meets the same failure leaves one line in the flight log.
        QTemporaryDir folder;
        diagnostics::FlightOptions options;
        options.directory = folder.path(); options.writeDelayMs = 1; options.retryMs = 20;
        options.reserveBytes = 0; options.eventsPerMinute = 100000;
        diagnostics::FlightRecorder recorder(options);
        diagnostics::installRecorder(&recorder);
        Network n; n.unavailable = true;
        QStringList outcomes;
        for (int retry = 0; retry < 3; ++retry) {
            auto name = n.publisher(root.path() + "/failing.json");
            name->changed = [&](QString state, QString detail) {
                outcomes << state;
                app::recordPublicNameStatus("public_name", state, detail);
            };
            name->ensure("Robert"); spin(100);
        }
        n.unavailable = false;
        {
            auto name = n.publisher(root.path() + "/failing.json");
            name->changed = [](QString state, QString detail) { app::recordPublicNameStatus("public_name", state, detail); };
            name->ensure("Robert"); spin(200);
        }
        diagnostics::installRecorder(nullptr);
        int logged{}, failures{};
        for (const auto& value : recorder.history().events) {
            const auto event = value.toObject();
            if (event["kind"] != "public_name") continue;
            ++logged;
            if (event["d"].toObject()["state"] == "unavailable") ++failures;
        }
        need(outcomes.count("unavailable") == 3 && n.submits == 1, "every retry meets the failure, then the name goes out");
        need(failures == 1 && logged == 2, "the repeated failure is logged once, then its recovery");
    }
    std::cout << "PASS " << checks << " public name chain reset checks\n";
}
