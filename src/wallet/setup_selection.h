#pragma once
#include "app/horizon_home.h"
#include <QString>
#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QStringList>
#include <optional>
namespace pgn::wallet {
struct WalletSetupSelection {
    QString dataDirectory,walletName{"PGN"};
    bool existing{}, walletDisabled{};
};
struct ExistingCoreNetworkSelection {
    int rpcPort{}, peerPort{};
    QStringList peers;
    bool p2pLoopbackOnly{};
};
// Task 82: a new node keeps its chain in the Horizon home and its wallet beside
// it (horizonWalletDirectory), never in %APPDATA% any more.
inline QString defaultCoreDataDirectory(const QString& genesis={}){
    return pgn::app::horizonChainDirectory(genesis);
}
// Where Beta 69 and earlier suggested the node folder. Read only, to find an
// existing wallet; the first-launch move copies it into the home.
inline QString legacyCoreDataDirectory(const QString& genesis={}){
    QString base;
#ifdef Q_OS_WIN
    const auto roaming=qEnvironmentVariable("APPDATA");
    if(!roaming.isEmpty())base=QDir(roaming).filePath("PGNCore");
#endif
    if(base.isEmpty())base=QDir(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)).filePath("PGNCore");
    // A fresh network gets its own suggested node folder. Existing configured
    // profiles retain their selected folder and keys without migration.
    static const QRegularExpression fingerprint("^[0-9a-fA-F]{64}$");
    return fingerprint.match(genesis).hasMatch()?QDir(base).filePath("networks/"+genesis.toLower().left(16)):base;
}
// This validation is read-only. A dialog can be opened/cancelled without
// installing a node, creating directories or touching an existing wallet.
inline QString validateWalletLocation(const QString& dataDirectory,const QString& applicationDirectory){
    const WalletSetupSelection choice{dataDirectory,"PGN",false};
    static const QRegularExpression name("^[A-Za-z0-9_-]{1,64}$");
    if(!name.match(choice.walletName).hasMatch())return "Use 1–64 letters, digits, underscores or hyphens for the wallet name.";
    if(choice.dataDirectory.isEmpty()||!QFileInfo(choice.dataDirectory).isAbsolute())return "Choose an absolute data folder.";
    const auto target=QDir::cleanPath(QFileInfo(choice.dataDirectory).absoluteFilePath());
    if(QDir(target).isRoot()||target.compare(QDir::cleanPath(QDir::homePath()),Qt::CaseInsensitive)==0)return "Choose a dedicated PGN Core folder.";
    const auto application=QFileInfo(applicationDirectory).canonicalFilePath();
    QFileInfo ancestor(target);while(!ancestor.exists()){
        const QFileInfo parent(ancestor.absolutePath());if(parent.filePath()==ancestor.filePath())break;ancestor=parent;
    }
    const auto resolved=ancestor.canonicalFilePath();
    if(resolved.isEmpty())return "The selected folder's parent is unavailable.";
    const auto effective=QDir::cleanPath(resolved+"/"+QDir(ancestor.absoluteFilePath()).relativeFilePath(target));
    if(!application.isEmpty()&&(effective.compare(application,Qt::CaseInsensitive)==0||effective.startsWith(application+"/",Qt::CaseInsensitive)))return "Keep wallet data outside the Horizon application folder.";
    if(QFileInfo(target).exists()&&!QFileInfo(target).isDir())return "Choose a folder, not a wallet file.";
    return {};
}
// A node folder that already holds chain data but no wallet at all. Creating the
// wallet there only adds it under wallets/; blocks and chain state stay as they are.
inline bool nodeFolderWithoutWallet(const QString& target){
    const QDir top(target);bool chainData=false;
    for(const auto& network:{top,QDir(top.filePath("testnet"))}){
        if(network.exists("wallet.dat"))return false;
        const QFileInfo wallets(network.filePath("wallets"));
        if(wallets.isSymLink())return false;
        if(wallets.exists()&&(!wallets.isDir()||!QDir(wallets.filePath()).entryList(QDir::AllEntries|QDir::NoDotAndDotDot|QDir::Hidden).isEmpty()))return false;
        chainData=chainData||network.exists("blocks")||network.exists("chainstate");
    }
    return chainData;
}
inline bool sameFolder(const QString& left,const QString& right){
    if(left.isEmpty()||right.isEmpty())return false;
#ifdef Q_OS_WIN
    constexpr auto sensitivity=Qt::CaseInsensitive;
#else
    constexpr auto sensitivity=Qt::CaseSensitive;
#endif
    return QDir::cleanPath(QFileInfo(left).absoluteFilePath()).compare(QDir::cleanPath(QFileInfo(right).absoluteFilePath()),sensitivity)==0;
}
// suggestedNodeFolder is this network's own suggested folder. A new wallet may go
// there even if the node already ran in it, as long as no wallet exists yet
// (zero manipulation, Robert 7 Dec). Any other non-empty folder still needs Open existing.
inline QString validateWalletSetup(const WalletSetupSelection& choice,const QString& applicationDirectory,const QString& suggestedNodeFolder={}){
    static const QRegularExpression name("^[A-Za-z0-9_-]{1,64}$");
    if(choice.walletDisabled&&(!choice.existing||!choice.walletName.isEmpty()))
        return "Choose an existing Core folder to run without a wallet.";
    if(!choice.walletDisabled&&!name.match(choice.walletName).hasMatch())
        return "Use 1–64 letters, digits, underscores or hyphens for the wallet name.";
    const auto invalid=validateWalletLocation(choice.dataDirectory,applicationDirectory);if(!invalid.isEmpty())return invalid;
    const auto target=QDir::cleanPath(QFileInfo(choice.dataDirectory).absoluteFilePath());
    if(choice.existing){
        if(!QFileInfo(target).isDir())return "Choose the existing PGN Core data folder.";
        const QDir directory(target);
        if(directory.exists("wallet.dat")&&!directory.exists("blocks")&&!directory.exists("chainstate")&&!directory.exists("wallets")&&!directory.exists("testnet"))return "This is a wallet folder, not a Core data folder. Select the node's data folder, or create a new node in an empty folder first. Existing wallet files are unchanged.";
        if(!directory.exists("blocks")&&!directory.exists("chainstate")&&!directory.exists("wallets")&&!directory.exists("testnet"))return "This folder does not contain an existing Core data layout.";
    }else if(QFileInfo(target).isDir()&&!QDir(target).entryList(QDir::AllEntries|QDir::NoDotAndDotDot|QDir::Hidden).isEmpty()&&
             !(!choice.walletDisabled&&sameFolder(target,suggestedNodeFolder)&&!QFileInfo(target).isSymLink()&&nodeFolderWithoutWallet(target)))return "Use an empty folder for a new wallet, or choose Open existing.";
    return {};
}
}
