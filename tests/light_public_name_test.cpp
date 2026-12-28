#include "app/horizon_light_public_name.h"
#include <QCoreApplication>
#include <QDateTime>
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

// Waits for what must happen, however busy the computer is, then a moment more for what must not.
template <class Condition> static void until(Condition reached) {
    QElapsedTimer clock; clock.start();
    while (!reached() && clock.elapsed() < 20000) QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
    spin(30);
}

// Accepts exactly the Social operations of the Light gateway.
struct Gateway {
    QString genesis = QString(64, 'a'), wallet = "0014" + QString(40, 'b'), social = wallet;
    QString address = "tpgn1example", state = "unlinked", display = "Robert", certificate;
    bool legacy{}, loseReply{}, foreignWallet{}, complete{true};
    int height = 86, linkReads{}, walletSignatures{}, profileSignatures{}, submits{}, forbidden{};
    QChar branch = '0';
    std::function<void(int)> onLinkRead;
    QByteArray submitted;
    QJsonObject opening;

    QString blockAt(int at) const { return at == 0 ? genesis : QString::number(at).rightJustified(63, '0') + branch; }

    void rpc(QString method, QJsonArray args, std::function<void(QJsonValue, QString)> done) {
        if (method == "getsocialdisplaylinks") {
            if (onLinkRead) onLinkRead(++linkReads);
            QJsonObject row{{"social_script", social}, {"complete", complete}, {"state", state}};
            if (state != "unlinked") row.insert("certificate_id", certificate);
            if (state == "linked") row.insert("display_name", display);
            done(QJsonObject{{"schema", "PGN_SOCIAL_CURRENT_DISPLAY_1"}, {"genesis", genesis},
                {"current_display_only", true}, {"permissions_granted", false},
                {"results", QJsonArray{row}}}, {});
        } else if (method == "getblockhash") {
            const auto at = args.at(0).toInt(-1);
            need(at >= 0, "a block height");
            if (at <= height) done(blockAt(at), {});
            else done({}, "Block height out of range");
        } else if (legacy && (method == "getpgnparticipants" || method == "submitsocialdisplaylink")) {
            done({}, "Verified Gold Social connection is unavailable");
        } else if (method == "getpgnparticipants") {
            need(args == QJsonArray({0, 1, address}), "exact mining address");
            done(QJsonObject{{"genesis", genesis}, {"bestblockhash", blockAt(height)}, {"height", height}, {"participants", QJsonArray{}}}, {});
        } else if (method == "submitsocialdisplaylink") {
            ++submits;
            submitted = args.at(0).toString().toUtf8();
            opening = args.at(1).toObject();
            if (loseReply) { done({}, "reply lost"); return; }
            social::NameLinkPacket packet;
            need(social::decodeNameLinkPacket(submitted, genesis, packet).isEmpty(), "valid certificate");
            state = "linked";
            certificate = packet.id;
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

static void age(const QString& path) {
    QFile file(path);
    need(file.open(QIODevice::ReadWrite) &&
         file.setFileTime(QDateTime::currentDateTime().addSecs(-120), QFileDevice::FileModificationTime), "an older submission");
}

int main(int argc, char** argv) {
    QCoreApplication application(argc, argv);
    QTemporaryDir root;
    need(root.isValid(), "isolated directory");
    {
        Gateway g; QString state;
        auto name = g.publisher(root.path() + "/fresh.json");
        name->changed = [&](QString value, QString) { state = value; };
        name->ensure({}); until([&] { return state == "unnamed"; });
        need(g.submits == 0 && g.walletSignatures == 0 && state == "unnamed", "an unsaved name publishes nothing, and says so");
        name->ensure("Robert"); until([&] { return state == "active"; });
        social::NameLinkPacket packet;
        need(g.submits == 1 && state == "active" && g.walletSignatures == 2, "Light Miner name is published once");
        need(social::decodeNameLinkPacket(g.submitted, g.genesis, packet).isEmpty() &&
             social::nameOpeningLabel(packet.statement, g.opening) == "Robert", "the saved name opens the signed consent");
        need(packet.socialScript == g.wallet && packet.nativeScript == g.wallet &&
             packet.operatorId == social::linkHash(QByteArray::fromHex(g.wallet.toLatin1())) &&
             packet.certificate["operator_proof"] == "b3BlcmF0b3I=" && packet.certificate["social_proof"] == "c29jaWFs",
             "both proofs bind the leaderboard identity");
        need(packet.statement["anchor_height"] == 80 && packet.statement["anchor_hash"] == g.blockAt(80),
             "the consent rests on a block that is unlikely to be replaced");
        for (int i = 0; i < 20; ++i) name->ensure("Robert");
        spin(30);
        need(g.submits == 1 && g.forbidden == 0, "no repeated work and no operation outside the gateway");
        age(root.path() + "/fresh.json");
        const auto first = packet.id; name->ensure("Somebody"); until([&] { return g.submits == 2; });
        need(g.submits == 2 && g.walletSignatures == 4 && social::decodeNameLinkPacket(g.submitted, g.genesis, packet).isEmpty() &&
             packet.previous == first, "another confirmed name follows the accepted one, signed by the same keys");
        g.display = "Somebody"; for (int i = 0; i < 20; ++i) name->ensure("Somebody");
        spin(30); need(g.submits == 2, "the new name is sent once");
    }
    for (const auto& [height, anchor] : {std::pair{0, 0}, std::pair{3, 0}, std::pair{6, 0}, std::pair{7, 1}}) {
        Gateway g; g.height = height;
        auto name = g.publisher(root.path() + "/short" + QString::number(height) + ".json");
        name->ensure("Robert"); until([&] { return g.submits == 1; });
        social::NameLinkPacket packet;
        need(g.submits == 1 && social::decodeNameLinkPacket(g.submitted, g.genesis, packet).isEmpty() &&
             packet.statement["anchor_height"] == anchor && packet.statement["anchor_hash"] == g.blockAt(anchor),
             "a short chain anchors the name at its first block");
    }
    {
        Gateway g; g.state = "linked"; g.certificate = QString(64, 'c');
        auto name = g.publisher(root.path() + "/known.json"); name->ensure("Roberta"); until([&] { return g.submits == 1; });
        social::NameLinkPacket packet;
        need(g.submits == 1 && social::decodeNameLinkPacket(g.submitted, g.genesis, packet).isEmpty() &&
             packet.previous == QString(64, 'c'), "another confirmed name follows the one the network shows");
    }
    {
        // Another computer of the same person publishes meanwhile.
        Gateway g;
        g.onLinkRead = [&g](int read) { if (read == 2) { g.state = "linked"; g.certificate = QString(64, 'c'); } };
        auto name = g.publisher(root.path() + "/taken.json"); name->ensure("Robert"); until([&] { return g.linkReads == 2; });
        need(g.walletSignatures == 1 && g.linkReads == 2 && g.submits == 0, "the association is read again before the second signature");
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
        { auto name = g.publisher(path); name->ensure("Robert"); until([&] { return g.submits == 1; }); }
        const auto first = g.submitted;
        need(g.submits == 1 && !first.isEmpty(), "interrupted publication");
        g.loseReply = false;
        { auto name = g.publisher(path); name->ensure("Robert"); until([&] { return g.submits == 2; }); }
        need(g.submits == 2 && g.submitted == first && g.walletSignatures == 2, "restart sends the same signed consent");
    }
    {
        Gateway g; g.loseReply = true;
        const auto path = root.path() + "/changed.json";
        auto name = g.publisher(path); name->ensure("Robert"); until([&] { return g.submits == 1; });
        const auto first = g.submitted;
        need(g.submits == 1, "failed publication");
        g.loseReply = false;
        name->ensure("Roberta"); spin(100);
        need(g.submits == 1, "another name waits until the first one had time to appear");
        name.reset();
        age(path);
        name = g.publisher(path); name->ensure("Roberta"); until([&] { return g.submits == 2; });
        social::NameLinkPacket packet;
        need(g.submits == 2 && g.submitted != first && social::decodeNameLinkPacket(g.submitted, g.genesis, packet).isEmpty() &&
             social::nameOpeningLabel(packet.statement, g.opening) == "Roberta", "the name can change while nothing is accepted");
    }
    {
        Gateway g; g.loseReply = true;
        const auto path = root.path() + "/accepted.json";
        { auto name = g.publisher(path); name->ensure("Robert"); until([&] { return g.submits == 1; }); }
        // That submission did arrive; only its answer was lost.
        g.loseReply = false; g.state = "linked"; g.certificate = QString(64, 'c');
        age(path);
        auto name = g.publisher(path); name->ensure("Roberta"); until([&] { return g.submits == 2; });
        social::NameLinkPacket packet;
        need(g.submits == 2 && g.walletSignatures == 4 && social::decodeNameLinkPacket(g.submitted, g.genesis, packet).isEmpty() &&
             packet.previous == QString(64, 'c'), "another name follows the accepted one, never beside it");
    }
    {
        Gateway g; g.loseReply = true;
        const auto path = root.path() + "/twice.json";
        { auto name = g.publisher(path); name->ensure("Robert"); until([&] { return g.submits == 1; }); }
        g.loseReply = false; g.branch = '1'; g.linkReads = 0;
        // Core holds the first certificate but cannot show it on this branch.
        g.onLinkRead = [&g](int read) { if (read == 2) { g.state = "unavailable"; g.complete = false; } };
        auto name = g.publisher(path); name->ensure("Robert"); until([&] { return g.linkReads == 2; });
        need(g.linkReads == 2 && g.walletSignatures == 2 && g.submits == 1, "no second first certificate");
    }
    {
        Gateway g; g.loseReply = true;
        const auto path = root.path() + "/reorganized.json";
        { auto name = g.publisher(path); name->ensure("Robert"); until([&] { return g.submits == 1; }); }
        const auto first = g.submitted;
        g.loseReply = false; g.branch = '1';
        { auto name = g.publisher(path); name->ensure("Robert"); until([&] { return g.submits == 2; }); }
        social::NameLinkPacket packet;
        need(g.submitted != first && social::decodeNameLinkPacket(g.submitted, g.genesis, packet).isEmpty() &&
             packet.statement["anchor_hash"] == g.blockAt(80) && social::nameOpeningLabel(packet.statement, g.opening) == "Robert",
             "a consent of an abandoned block is signed again");
    }
    {
        Gateway g; g.social = "0014" + QString(40, 'd');
        auto name = g.publisher(root.path() + "/portable.json", true);
        name->ensure("Robert"); until([&] { return g.submits == 1; });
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
