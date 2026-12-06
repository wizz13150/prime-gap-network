#include "app/horizon_light_public_name.h"
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QTemporaryDir>
#include <iostream>

using namespace pgn;
static int checks{};
static void need(bool ok, const char* what) { if (!ok) { std::cerr << "FAIL " << what << '\n'; std::exit(1); } ++checks; }
static void spin(int milliseconds) {
    QElapsedTimer clock; clock.start();
    while (clock.elapsed() < milliseconds) QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
}

// Accepts exactly the Social operations of the Light gateway.
struct Gateway {
    QString genesis = QString(64, 'a'), wallet = "0014" + QString(40, 'b'), social = wallet;
    QString address = "tpgn1example", tip = QString(64, 'e'), state = "unlinked";
    bool legacy{}, loseReply{}, foreignWallet{};
    int walletSignatures{}, profileSignatures{}, submits{}, forbidden{};
    QByteArray submitted;
    QJsonObject opening;

    void rpc(QString method, QJsonArray args, std::function<void(QJsonValue, QString)> done) {
        if (method == "getsocialdisplaylinks") {
            done(QJsonObject{{"schema", "PGN_SOCIAL_CURRENT_DISPLAY_1"}, {"genesis", genesis},
                {"current_display_only", true}, {"permissions_granted", false},
                {"results", QJsonArray{QJsonObject{{"social_script", social}, {"complete", true}, {"state", state}}}}}, {});
        } else if (method == "getblockhash") {
            done(tip, {});
        } else if (legacy && (method == "getpgnparticipants" || method == "submitsocialdisplaylink")) {
            done({}, "Verified Gold Social connection is unavailable");
        } else if (method == "getpgnparticipants") {
            need(args == QJsonArray({0, 1, address}), "exact mining address");
            done(QJsonObject{{"genesis", genesis}, {"bestblockhash", tip}, {"height", 86}, {"participants", QJsonArray{}}}, {});
        } else if (method == "submitsocialdisplaylink") {
            ++submits;
            submitted = args.at(0).toString().toUtf8();
            opening = args.at(1).toObject();
            if (loseReply) { done({}, "reply lost"); return; }
            social::NameLinkPacket packet;
            need(social::decodeNameLinkPacket(submitted, genesis, packet).isEmpty(), "valid certificate");
            state = "linked";
            done(QJsonObject{{"schema", "PGN_SOCIAL_DISPLAY_SUBMIT_2"}, {"genesis", genesis}, {"event_id", packet.id},
                {"permissions_granted", false}, {"state", "accepted_local"}}, {});
        } else {
            ++forbidden;
            done({}, "Unsupported Gold Social operation");
        }
    }
    std::unique_ptr<app::LightPublicName> publisher(const QString& recovery, bool portable = false) {
        app::LightPublicName::SignProfile profile;
        if (portable) profile = [this](QByteArray, auto done) { ++profileSignatures; done("cHJvZmlsZQ==", {}); };
        return std::make_unique<app::LightPublicName>(
            [this](QString method, QJsonArray args, auto done) { rpc(method, args, std::move(done)); },
            [this](const QString& method, const QJsonArray& args, auto done) {
                if (method == "socialIdentity") {
                    done(QJsonObject{{"address", address}, {"script", foreignWallet ? "0014" + QString(40, '9') : wallet}}, {});
                    return;
                }
                need(method == "signPublicName" && args.size() == 3 && args.at(0) == wallet, "protected name signature only");
                ++walletSignatures;
                done(QJsonObject{{"signature", args.at(1) == "operator" ? "b3BlcmF0b3I=" : "c29jaWFs"}}, {});
            }, std::move(profile), social::Identity{genesis, social}, recovery, nullptr);
    }
};

int main(int argc, char** argv) {
    QCoreApplication application(argc, argv);
    QTemporaryDir root;
    need(root.isValid(), "isolated directory");
    {
        Gateway g; QString state;
        auto name = g.publisher(root.path() + "/fresh.json");
        name->changed = [&](QString value, QString) { state = value; };
        name->ensure({}); spin(30);
        need(g.submits == 0 && state.isEmpty(), "an unsaved name publishes nothing");
        name->ensure("Robert"); spin(150);
        social::NameLinkPacket packet;
        need(g.submits == 1 && state == "active" && g.walletSignatures == 2, "Light Miner name is published once");
        need(social::decodeNameLinkPacket(g.submitted, g.genesis, packet).isEmpty() &&
             social::nameOpeningLabel(packet.statement, g.opening) == "Robert", "the saved name opens the signed consent");
        need(packet.socialScript == g.wallet && packet.nativeScript == g.wallet &&
             packet.operatorId == social::linkHash(QByteArray::fromHex(g.wallet.toLatin1())) &&
             packet.certificate["operator_proof"] == "b3BlcmF0b3I=" && packet.certificate["social_proof"] == "c29jaWFs",
             "both proofs bind the leaderboard identity");
        for (int i = 0; i < 20; ++i) name->ensure("Robert");
        spin(30);
        need(g.submits == 1 && g.forbidden == 0, "no repeated work and no operation outside the gateway");
    }
    for (const auto state : {"linked", "withdrawn", "conflict"}) {
        Gateway g; g.state = state;
        auto name = g.publisher(root.path() + '/' + state + ".json");
        name->ensure("Robert"); spin(50);
        need(g.walletSignatures == 0 && g.submits == 0, "an existing association is preserved");
    }
    {
        Gateway g; g.legacy = true;
        const auto path = root.path() + "/legacy.json";
        auto name = g.publisher(path); name->ensure("Robert"); spin(50);
        need(g.walletSignatures == 0 && !QFile::exists(path), "an older Work service leaves no partial consent");
    }
    {
        Gateway g; g.loseReply = true;
        const auto path = root.path() + "/retry.json";
        { auto name = g.publisher(path); name->ensure("Robert"); spin(100); }
        const auto first = g.submitted;
        need(g.submits == 1 && !first.isEmpty(), "interrupted publication");
        g.loseReply = false;
        { auto name = g.publisher(path); name->ensure("Robert"); spin(100); }
        need(g.submits == 2 && g.submitted == first && g.walletSignatures == 2, "restart sends the same signed consent");
    }
    {
        Gateway g; g.loseReply = true;
        const auto path = root.path() + "/reorganized.json";
        { auto name = g.publisher(path); name->ensure("Robert"); spin(100); }
        const auto first = g.submitted;
        g.loseReply = false; g.tip = QString(64, 'f');
        { auto name = g.publisher(path); name->ensure("Robert"); spin(100); }
        social::NameLinkPacket packet;
        need(g.submitted != first && social::decodeNameLinkPacket(g.submitted, g.genesis, packet).isEmpty() &&
             packet.statement["anchor_hash"] == g.tip && social::nameOpeningLabel(packet.statement, g.opening) == "Robert",
             "a consent of an abandoned block is signed again");
    }
    {
        Gateway g; g.social = "0014" + QString(40, 'd');
        auto name = g.publisher(root.path() + "/portable.json", true);
        name->ensure("Robert"); spin(150);
        social::NameLinkPacket packet;
        need(g.submits == 1 && g.profileSignatures == 1 && g.walletSignatures == 1 &&
             social::decodeNameLinkPacket(g.submitted, g.genesis, packet).isEmpty() && packet.socialScript == g.social &&
             packet.nativeScript == g.wallet, "an imported profile signs its own side");
    }
    {
        Gateway g; g.foreignWallet = true;
        auto name = g.publisher(root.path() + "/foreign.json"); name->ensure("Robert"); spin(50);
        need(g.walletSignatures == 0 && g.submits == 0, "another wallet cannot name this miner");
    }
    std::cout << "PASS " << checks << " Light Miner public name checks\n";
}
