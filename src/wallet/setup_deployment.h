#pragma once
#include "wallet/core_profile.h"
#include "wallet/setup_selection.h"
#include <QJsonDocument>
#include <QSaveFile>
#include <QCryptographicHash>
#include <QHostAddress>
#include <QJsonArray>
#include <QSet>
#include <functional>
namespace pgn::wallet {
struct WalletSetupDeployment {QJsonObject profile;QString error;};
inline QString validateExistingCoreNetwork(const ExistingCoreNetworkSelection& network, int loopbackP2pPort)
{
    if (network.rpcPort < 1 || network.rpcPort > 65535 ||
        network.peerPort < 1 || network.peerPort > 65535 || network.rpcPort == network.peerPort) {
        return "Choose two different ports between 1 and 65535.";
    }
    if (loopbackP2pPort > 0 && loopbackP2pPort <= 65535 &&
        loopbackP2pPort != network.rpcPort && loopbackP2pPort != network.peerPort) {
        return "Horizon is configured to listen for peers on a different local port.";
    }
    if (network.peers.size() > 64) return "Enter at most 64 Core peers.";
    static const QRegularExpression endpoint(
        R"(\A(?:\[([0-9A-Fa-f:.]+)\]|([A-Za-z0-9.-]+)):([0-9]{1,5})\z)");
    static const QRegularExpression hostname(
        R"(\A(?:[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?\.)*[A-Za-z0-9](?:[A-Za-z0-9-]{0,61}[A-Za-z0-9])?\.?\z)");
    QSet<QString> seen;
    for (const auto& peer : network.peers) {
        if (peer.size() > 260) return "A Core peer endpoint is too long.";
        const auto parts = endpoint.match(peer);
        if (!parts.hasMatch()) return "Enter each peer as host:port or [IPv6]:port.";
        const int port = parts.captured(3).toInt();
        if (port < 1 || port > 65535) return "Enter a valid peer port between 1 and 65535.";
        QHostAddress address;
        QString host;
        if (!parts.captured(1).isEmpty()) {
            if (!address.setAddress(parts.captured(1)) || address.protocol() != QAbstractSocket::IPv6Protocol) {
                return "Enter a valid IPv6 peer address.";
            }
            host = address.toString();
        } else {
            const auto name = parts.captured(2);
            if (address.setAddress(name)) {
                host = address.toString();
            } else {
                if (name.size() > 253 || !hostname.match(name).hasMatch()) return "Enter a valid peer hostname.";
                host = name.toLower();
                if (host.endsWith('.')) host.chop(1);
            }
        }
        const auto addressKey = host + '|' + QString::number(port);
        if (seen.contains(addressKey)) return "Enter each Core peer only once.";
        seen.insert(addressKey);
    }
    return {};
}
inline WalletSetupDeployment selectedWalletDeployment(const QJsonObject& verifiedBundle,
    const WalletSetupSelection& choice, const QString& applicationRoot,
    const std::optional<ExistingCoreNetworkSelection>& existingNetwork = std::nullopt, int loopbackP2pPort = 0)
{
    static const QRegularExpression genesisPattern("^[0-9a-fA-F]{64}$");
    const auto genesis=verifiedBundle.value("genesis_hash").toString();
    const auto suggested=genesisPattern.match(genesis).hasMatch()?defaultCoreDataDirectory(genesis):QString{};
    const auto invalid=validateWalletSetup(choice,applicationRoot,suggested);if(!invalid.isEmpty())return {{},invalid};
    QJsonObject profile;
    for(const auto* key:{"product","chain","frontend","executable","executable_sha256","genesis_hash","rpc_port","peer_port","peers"})profile.insert(key,verifiedBundle.value(key));
    if(choice.existing&&verifiedBundle.value("p2p_loopback_only")==true)profile.insert("p2p_loopback_only",true);
    if (existingNetwork) {
        if (!choice.existing) return {{}, "Existing network settings require an existing Core folder."};
        const auto networkError = validateExistingCoreNetwork(*existingNetwork, loopbackP2pPort);
        if (!networkError.isEmpty()) return {{}, networkError};
        profile.insert("rpc_port", existingNetwork->rpcPort);
        profile.insert("peer_port", existingNetwork->peerPort);
        profile.insert("peers", QJsonArray::fromStringList(existingNetwork->peers));
        if(existingNetwork->p2pLoopbackOnly)profile.insert("p2p_loopback_only",true);
    }
    profile.insert("schema","pgn-core-deployment-3");profile.insert("wallet",choice.walletName);
    if(choice.walletDisabled)profile.insert("wallet_disabled",true);
    const auto directory=QDir::cleanPath(QFileInfo(choice.dataDirectory).absoluteFilePath());
    profile.insert("data_directory",directory);profile.insert("approved_data_directory",directory);profile.insert("data_directory_origin","user_setup");profile.insert("create_wallet",!choice.existing);
    // Task 82: in the suggested node folder the wallet goes beside the chain,
    // in the Horizon home's wallet folder, so a chain reset never reaches it.
    // A folder the user picked elsewhere keeps its wallets inside, as before.
    if(!choice.walletDisabled&&sameFolder(directory,suggested)){
        const auto wallets=pgn::app::horizonWalletDirectory(genesis);
        const auto inside=QDir(directory).filePath(verifiedBundle.value("chain")=="test"?"testnet/wallets":"wallets");
        if(!wallets.isEmpty()&&!QDir(inside).exists())profile.insert("wallet_directory",QDir::cleanPath(wallets));
    }
    if(choice.existing&&!choice.walletDisabled&&verifiedBundle.value("wallet_disabled")==true)
        profile.insert("wallet_disabled",false);
    const auto error=CoreProfile::fromJson(profile).validate(applicationRoot);return error.isEmpty()?WalletSetupDeployment{profile,{}}:WalletSetupDeployment{{},error};
}
// Called only after an explicit creation/open selection. Publishes configuration only:
// the selected Core data directory and wallet are created by the subsequent
// verified Core lifecycle, never while a user is browsing or cancelling.
inline QString publishWalletSetup(const QString& runtimeDirectory,const WalletSetupDeployment& selection){
    if(!selection.error.isEmpty()||selection.profile.isEmpty())return "A validated wallet setup selection is required.";
    if(!QFileInfo(runtimeDirectory).isAbsolute()||QDir(runtimeDirectory).isRoot())return "A dedicated user configuration directory is required.";
    const auto target=QDir(runtimeDirectory).filePath("wallet-core.json");
    if(QFileInfo::exists(target))return "Existing wallet configuration requires a controlled change, not an implicit overwrite.";
    const auto bytes=QJsonDocument(selection.profile).toJson(QJsonDocument::Compact);if(bytes.size()>32768)return "Wallet configuration exceeds its size bound.";
    if(!QDir().mkpath(runtimeDirectory))return "Wallet configuration directory unavailable.";
    QSaveFile file(target);if(!file.open(QIODevice::WriteOnly)||file.write(bytes)!=bytes.size()||!file.commit())return "Wallet configuration could not be saved; wallet data was not installed.";
    return {};
}
inline bool preservesExistingCoreForWalletModeChange(const QJsonObject& current,const QJsonObject& next){
    if(current.value("wallet_disabled").toBool()==next.value("wallet_disabled").toBool())return true;
    if(next.value("create_wallet")!=false||!next.value("wallet_disabled").isBool())return false;
    for(const auto* key:{"data_directory","approved_data_directory","peers","p2p_loopback_only"})
        if(current.value(key)!=next.value(key))return false;
    return true;
}
inline QString stageWalletSetupChange(const QString& runtimeDirectory,const WalletSetupDeployment& selection,const QByteArray& expectedBase){
    if(!selection.error.isEmpty()||selection.profile.isEmpty())return "A validated folder selection is required.";
    QFile current(runtimeDirectory+"/wallet-core.json");if(!current.open(QIODevice::ReadOnly)||current.size()>32768)return "Current Core settings are unavailable.";
    const auto bytes=current.readAll();if(bytes!=expectedBase)return "Core settings changed while setup was open. Reopen setup.";
    const auto base=QJsonDocument::fromJson(bytes).object();
    for(const auto* key:{"product","chain","genesis_hash","executable","executable_sha256","frontend","rpc_port","peer_port"})if(base.value(key)!=selection.profile.value(key))return "Folder changes must preserve the verified Core build and network. Component updates are separate.";
    if(!preservesExistingCoreForWalletModeChange(base,selection.profile))
        return "Changing wallet mode must keep the existing Core folder and network settings.";
    const auto pending=runtimeDirectory+"/wallet-pending-setup.json";if(QFileInfo::exists(pending))return "A folder change is already pending. Cancel it before selecting another folder.";
    const auto encoded=QJsonDocument(QJsonObject{{"schema","PGN_PENDING_CORE_SETUP_V1"},{"base_sha256",QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex())},{"profile",selection.profile}}).toJson(QJsonDocument::Compact);
    QSaveFile file(pending);if(!file.open(QIODevice::WriteOnly)||file.write(encoded)!=encoded.size()||!file.commit())return "The pending folder change could not be saved.";
    return {};
}
// Called only after native ownership inspection confirms the old Core is dead.
// It changes one configuration receipt, never an existing data directory.
inline QString activatePendingWalletSetup(const QString& runtimeDirectory,const QString& applicationRoot,CoreProfile& profile,
                                          const std::function<QString()>& retirePreviousOwner={}){
    const auto target=runtimeDirectory+"/wallet-core.json",pending=runtimeDirectory+"/wallet-pending-setup.json";
    QFile staged(pending);if(!staged.exists())return {};
    if(!staged.open(QIODevice::ReadOnly)||staged.size()>40000)return "The pending Core folder selection is unreadable.";
    const auto intent=QJsonDocument::fromJson(staged.readAll()).object();staged.close();
    QFile current(target);if(!current.open(QIODevice::ReadOnly)||current.size()>32768)return "Current Core settings are unavailable; pending change retained.";
    const auto base=current.readAll();current.close();const auto next=intent.value("profile").toObject();
    const auto nextBytes=QJsonDocument(next).toJson(QJsonDocument::Compact);
    const auto currentJson=QJsonDocument::fromJson(base).object();
    if(intent.value("schema")!="PGN_PENDING_CORE_SETUP_V1")return "The pending Core folder selection has an unsupported format.";
    for(const auto* key:{"product","chain","genesis_hash","executable","executable_sha256","frontend","rpc_port","peer_port"})if(currentJson.value(key)!=next.value(key))return "Pending Core folder selection belongs to another network or build.";
    if(!preservesExistingCoreForWalletModeChange(currentJson,next))
        return "Pending wallet mode change belongs to another Core folder or network configuration.";
    // Recovery after atomic publication but before removing the intent.
    if(currentJson!=next&&intent.value("base_sha256").toString()!=QString::fromLatin1(QCryptographicHash::hash(base,QCryptographicHash::Sha256).toHex()))return "Core settings changed; pending folder change was not applied.";
    auto candidate=CoreProfile::fromJson(next);const auto invalid=candidate.validate(applicationRoot);if(!invalid.isEmpty())return invalid;
    const auto layout=validateWalletSetup({candidate.dataDirectory,candidate.walletName,!candidate.createWallet,candidate.walletDisabled},applicationRoot);
    if(!layout.isEmpty()&&currentJson!=next)return layout;
    if(currentJson!=next&&currentJson.value("wallet_disabled").toBool()!=candidate.walletDisabled){
        const auto verifiedBase=CoreProfile::fromJson(currentJson);
        if(coreOwnershipBinding(verifiedBase,0,{})!=coreOwnershipBinding(profile,0,{})
           ||verifiedBase.createWallet!=profile.createWallet||verifiedBase.peers!=profile.peers)
            return "Core settings changed after the existing owner and build were verified.";
        if(QFileInfo::exists(runtimeDirectory+"/wallet-owned.json")){
            if(!retirePreviousOwner)return "Waiting for verification of the previous Core owner.";
            const auto retirementError=retirePreviousOwner();
            if(!retirementError.isEmpty())return retirementError;
        }
    }
    if(currentJson!=next){QSaveFile output(target);if(!output.open(QIODevice::WriteOnly)||output.write(nextBytes)!=nextBytes.size()||!output.commit())return "Pending folder selection could not be activated.";}
    if(!QFile::remove(pending))return "Folder selection saved; pending confirmation could not be cleared. Reopen to recover.";
    profile=candidate;return {};
}
}
