// Settings that Beta 61 to 63 no longer applied: Full Node peering, an existing
// Core without a wallet, the startup mode switch and expired audit assignments.
// Also the measured answers of the full node shown beside the mode switch.
#include "app/horizon_gold_host_config.h"
#include "ui/audit_slot_presentation.h"
#include "ui/horizon_role_selector.h"
#include "wallet/core_profile.h"
#include <QApplication>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QToolButton>
#include <iostream>

static int failures = 0;
static void check(bool okay, const char* label) {
    if (okay) return;
    ++failures;
    std::cerr << "FAIL " << label << '\n';
}

static void peers() {
    using pgn::app::fullNodePeerArguments;
    const QStringList peer{"peer.example:30102"};
    check(fullNodePeerArguments(true, 0, 30101, peer, false) ==
              QStringList{"-listen=1", "-discover=1", "-addnode=peer.example:30102"},
          "a Gold Full Node accepts and discovers peers");
    const QStringList relay{"-listen=1", "-discover=0", "-bind=127.0.0.1:55542", "-connect=peer.example:30102"};
    check(fullNodePeerArguments(true, 55542, 55541, peer, true) == relay, "a local relay keeps its listener and peers");
    check(fullNodePeerArguments(true, 55542, 55541, peer, false) == relay, "a configured host relay behaves the same");
    check(fullNodePeerArguments(true, 55542, 55541, {}, true).contains("-connect=0"),
          "a local relay without peers does not use its address book");
    check(!fullNodePeerArguments(true, 55541, 55541, peer, true).contains("-bind=127.0.0.1:55541"),
          "the RPC port is never used for peers");
    check(fullNodePeerArguments(false, 0, 30101, peer, false) ==
              QStringList{"-listen=0", "-discover=0", "-connect=peer.example:30102"},
          "other networks keep their policy");
}

static void gatewayRestartDelay() {
    using pgn::app::goldGatewayRetryDelayMs;
    check(goldGatewayRetryDelayMs(0) == 0 && goldGatewayRetryDelayMs(-1) == 0, "a healthy gateway restarts at once");
    check(goldGatewayRetryDelayMs(1) == 2500 && goldGatewayRetryDelayMs(2) == 5000 && goldGatewayRetryDelayMs(3) == 10000
              && goldGatewayRetryDelayMs(4) == 20000 && goldGatewayRetryDelayMs(5) == 40000,
          "a gateway that keeps ending waits twice as long each time");
    check(goldGatewayRetryDelayMs(6) == 60000 && goldGatewayRetryDelayMs(1000) == 60000,
          "the wait never exceeds a minute");
    check(pgn::app::GoldGatewayStableRunMs == 60000, "a minute of running counts as a healthy start");
}

// A busy node is not a lost node (ALEX, 23 Dec 2026): its gateway stays, and a silence that lasts still ends it.
static void gatewayStaysWithABusyNode() {
    pgn::app::GoldGatewayCoreSilence silence;
    check(!silence.tooLong(true, 0) && !silence.tooLong(false, 2500) && !silence.tooLong(false, 60000)
              && !silence.tooLong(false, 122499), "a node silent for less than two minutes keeps its gateway");
    check(silence.tooLong(false, 122500) && silence.tooLong(false, 200000), "a node silent for two minutes loses it");
    check(!silence.tooLong(true, 202500) && !silence.tooLong(false, 205000) && !silence.tooLong(false, 324999)
              && silence.tooLong(false, 325000), "an answer starts the count again");
}

// A new install has no gateway folder; its gateway.log must still open (Sandbox test, Beta 71).
static void gatewayDirectory() {
    using pgn::app::prepareGoldGatewayDirectory;
    QTemporaryDir root;
    check(root.isValid(), "a temporary folder for the gateway");
    const QString directory = QDir(root.path()).filePath("runtime/gold-gateway");
    QFile before(QDir(directory).filePath("gateway.log"));
    check(!before.open(QIODevice::Append), "a log in a missing folder cannot be opened");
    check(prepareGoldGatewayDirectory(directory) && QFileInfo(directory).isDir(), "the gateway folder is created");
    QFile after(QDir(directory).filePath("gateway.log"));
    check(after.open(QIODevice::Append), "the gateway log then opens");
    after.close();
    check(prepareGoldGatewayDirectory(directory), "an existing gateway folder is kept");
    check(!prepareGoldGatewayDirectory(QString{}), "no folder without a path");
    QFile blocker(QDir(root.path()).filePath("blocker"));
    check(blocker.open(QIODevice::WriteOnly), "a file where a folder is expected");
    blocker.close();
    check(!prepareGoldGatewayDirectory(blocker.fileName()), "a file in the folder's place is refused");
}

static void workTransport() {
    using pgn::app::fullNodeWorkTransportArguments;
    QJsonObject on{{"neighbour_relay", true}};
    check(fullNodeWorkTransportArguments(true, on) == QStringList{"-pgnworkp2p=1"},
          "a Gold full node with the neighbour relay opens Core's Work transport");
    check(fullNodeWorkTransportArguments(true, {}).isEmpty(), "without the relay setting the transport stays off");
    check(fullNodeWorkTransportArguments(true, QJsonObject{{"neighbour_relay", false}}).isEmpty(),
          "a relay set to false keeps the transport off");
    check(fullNodeWorkTransportArguments(true, QJsonObject{{"neighbour_relay", "true"}}).isEmpty(),
          "only a real true opens the transport");
    check(fullNodeWorkTransportArguments(false, on).isEmpty(), "a node off the Gold testnet never opens it");
    // Issuer-free chain: the provisioned serve.json has no neighbour_relay, the transport opens anyway.
    using pgn::app::issuerFreeGenesis;
    check(pgn::app::fullNodeSeedArgument(true) == QStringLiteral("-fixedseeds=1")
              && pgn::app::fullNodeSeedArgument(false) == QStringLiteral("-fixedseeds=0"),
          "only the issuer-free chain keeps the Core's compiled first contacts");
    using pgn::app::fullNodeMeetsPeersDirectly;
    using pgn::app::fullNodePortMappingArguments;
    check(fullNodeMeetsPeersDirectly(true, 0, 31570, false) && !fullNodeMeetsPeersDirectly(true, 18444, 31570, false)
              && !fullNodeMeetsPeersDirectly(true, 0, 31570, true) && !fullNodeMeetsPeersDirectly(false, 0, 31570, false),
          "only a Gold node without a local relay or loopback meets its peers directly");
    check(fullNodePortMappingArguments(true, true).isEmpty()
              && fullNodePortMappingArguments(true, false) == QStringList{"-natpmp=0"}
              && fullNodePortMappingArguments(false, true) == QStringList{"-natpmp=0"},
          "only a direct node of the issuer-free chain keeps the Core's port mapping, and a proxy still turns it off");
    check(pgn::app::fullNodePeerArguments(true, 0, 31570, {"57.129.193.218:31569"}, false)
              == QStringList({"-listen=1", "-discover=1", "-addnode=57.129.193.218:31569"}),
          "a Beta 71 node listens, tells its address and adds its first contact");
    check(issuerFreeGenesis(QString::fromLatin1(pgn::app::GoldTestnetGenesis))
              && issuerFreeGenesis(QStringLiteral("1042AED3BEFF69A19B9AAD347C404FB6A3CE7517B69DF7F3A7EA67C1369254C5")),
          "the Beta 71 testnet is the issuer-free genesis");
    check(!issuerFreeGenesis(QStringLiteral("7fb1c946a860bba3202a2ff1624bc13eb957d6221a73b168dd216cd2ccdb870b"))
              && !issuerFreeGenesis({}), "an issuer chain keeps its serve.json choice");
    check(fullNodeWorkTransportArguments(true, {}, true) == QStringList{"-pgnworkp2p=1"},
          "an issuer-free Gold full node always opens Core's Work transport");
    check(fullNodeWorkTransportArguments(false, {}, true).isEmpty(), "but never off the Gold testnet");
}

static void profile(const QDir& folder) {
    using namespace pgn::wallet;
    QFile program(folder.filePath("pgn-core.exe"));
    check(program.open(QIODevice::WriteOnly) && program.write("never executed") > 0, "fixture");
    program.close();
    const auto data = folder.filePath("chain");
    QDir().mkpath(data);
    QJsonObject json{{"schema", "pgn-core-deployment-3"}, {"product", "PGN Core"}, {"chain", "test"},
        {"frontend", "daemon"}, {"executable", program.fileName()}, {"executable_sha256", QString(64, 'a')},
        {"genesis_hash", QString(64, 'b')}, {"rpc_port", 55541}, {"peer_port", 55542},
        {"peers", QJsonArray{"peer.example:443"}}, {"data_directory", data}, {"approved_data_directory", data},
        {"data_directory_origin", "user_setup"}, {"create_wallet", false}, {"wallet", "PGN"},
        {"wallet_disabled", false}, {"p2p_loopback_only", true}, {"pgn_work_transport", "pgnwork-v1"}};
    const auto current = CoreProfile::fromJson(json);
    check(current.p2pLoopbackOnly && current.explicitWalletMode && !current.walletDisabled, "saved settings are read");
    auto bare = json;
    bare.remove("wallet_disabled");
    bare.remove("p2p_loopback_only");
    const auto previous = CoreProfile::fromJson(bare);
    check(!previous.p2pLoopbackOnly && !previous.explicitWalletMode, "an ordinary profile is unchanged");

    // A Core started by Beta 61 to 63 has a receipt without these settings.
    const auto older = coreOwnershipBinding(previous, 4242, "77");
    check(verifyCoreOwnership(current, older, 4242, "77", program.fileName()).isEmpty(),
          "a Core started by an earlier release is recognized");
    check(!verifyCoreOwnership(current, older, 4243, "77", program.fileName()).isEmpty(), "another process is refused");
    check(!verifyCoreOwnership(current, older, 4242, "78", program.fileName()).isEmpty(), "another start is refused");
    auto otherPort = older;
    otherPort.insert("peer_port", 1);
    check(!verifyCoreOwnership(current, otherPort, 4242, "77", program.fileName()).isEmpty(), "another port is refused");
    auto otherMode = coreOwnershipBinding(current, 4242, "77");
    check(verifyCoreOwnership(current, otherMode, 4242, "77", program.fileName()).isEmpty(), "a current receipt is recognized");
    otherMode.insert("wallet_disabled", true);
    check(!verifyCoreOwnership(current, otherMode, 4242, "77", program.fileName()).isEmpty(), "another wallet mode is refused");
    check(!verifyCoreOwnership(previous, coreOwnershipBinding(current, 4242, "77"), 4242, "77", program.fileName()).isEmpty(),
          "a receipt with other settings is refused");

    json.insert("wallet", "");
    json.insert("wallet_disabled", true);
    const auto walletless = CoreProfile::fromJson(json);
    check(walletless.walletDisabled && walletless.walletName.isEmpty(), "an existing Core can run without a wallet");
    json.insert("wallet", "PGN");
    check(!CoreProfile::fromJson(json).walletDisabled, "a wallet name contradicts a disabled wallet");
}

static void auditSlot() {
    const QJsonObject report{{"jobs", QJsonArray{QJsonObject{{"slot", 0}, {"state", "assigned"}, {"expired", true}}}}};
    const auto slot = pgn::ui::auditSlotIndicator(report, 0, true);
    check(slot.state == "expired" && slot.label == "Assignment expired", "an expired audit assignment has a name");
}

static void roleSwitch() {
    int requests = 0;
    QWidget window;
    QLabel notice;
    pgn::ui::HorizonRoleSelector selector({pgn::app::HorizonRole::LightMiner, {}},
        [&](pgn::app::HorizonRole role) {
            requests += role == pgn::app::HorizonRole::FullNode;
            return true;
        }, &notice, &window);
    auto* mode = selector.findChild<QAbstractButton*>("pgn-startup-role-switch");
    check(mode, "the startup mode is a switch");
    if (!mode) return;
    const auto answer = [&](const char* button) {
        mode->click();
        auto* dialog = window.findChild<QMessageBox*>("pgn-startup-role-confirmation");
        check(dialog, "a restart asks for confirmation");
        if (dialog) dialog->findChild<QAbstractButton*>(button)->click();
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    };
    answer("pgn-startup-role-cancel");
    check(requests == 0, "cancelling keeps the current mode");
    answer("pgn-startup-role-restart");
    check(requests == 1, "confirming restarts in the other mode");
}

// Beside the switch: the word for the whole network (Beta 136, Alex 18 Dec 2026), from the full node's index. The waits
// this Horizon measured stay in the tooltip. Never an invented capacity (tests/network_index_view_test.cpp draws the rest).
static void fullNodeAnswers() {
    QWidget window;
    QLabel notice;
    pgn::ui::HorizonRoleSelector selector({pgn::app::HorizonRole::FullNode, {}},
        [](pgn::app::HorizonRole) { return true; }, &notice, &window);
    auto* label = selector.findChild<QLabel*>("pgn-startup-gateway-exchanges");
    check(label && !selector.findChild<QLabel*>("pgn-startup-coordination-capacity"), "the coordination estimate is gone");
    if (!label) return;
    check(label->text() == "Network · Unknown", "nothing is known before the first index");
    check(!label->text().contains("Coordination"), "no coordination capacity");
    selector.recordGatewayExchange({"node.example", 0.31, false});
    check(label->text() == "Network · Unknown", "a measured wait does not make up a network word");
    check(label->toolTip().contains("Full node · answers in 0.3 s · 0 refused in 10 min"), "the measured answer is in the tooltip");
    check(label->toolTip().contains("node.example"), "the tooltip names the node");
    selector.recordGatewayExchange({"node.example", 3.0, true});
    check(label->toolTip().contains("Full node · answers in 0.3 s · 1 refused in 10 min"), "a refusal is counted");
    selector.setNetworkIndex(QJsonObject{{"schema", "PGN_NETWORK_INDEX_V1"}, {"state", "busy"}, {"reason", "places_at_70"},
                                         {"coverage", QJsonObject{{"proven", 2}, {"declared", 0}, {"known", 2}}}});
    check(label->text() == "Network · Busy", "the full node's word is shown");
    check(label->toolTip().contains("From 2 proven full nodes of 2 known."), "the coverage is named");
    check(label->toolTip().contains("seen in the chain over 24 hours") && !selector.findChild<QToolButton*>(),
          "the word itself says which nodes are added up: no question mark beside it");
}

int main(int argc, char** argv) {
    QApplication application(argc, argv);
    QTemporaryDir folder;
    peers();
    gatewayRestartDelay();
    gatewayStaysWithABusyNode();
    gatewayDirectory();
    workTransport();
    profile(QDir(folder.path()));
    auditSlot();
    roleSwitch();
    fullNodeAnswers();
    std::cout << (failures ? "FAILED " : "PASS ") << failures << '\n';
    return failures != 0;
}
