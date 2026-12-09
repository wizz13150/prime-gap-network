#pragma once
// First-start assistant, page 2: "I have one…". The user points at the data
// folder of a PGN Core used before. Only names are read here; the wallet view
// verifies the node and the wallet when it opens them.
#include "wallet/setup_selection.h"

#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>

namespace pgn::app {

struct ExistingCoreFolder {
    QString error;       // empty: the folder can be opened
    QString walletName;  // the single wallet found in it
};

inline ExistingCoreFolder inspectExistingCoreFolder(const QString& folder, bool testnet, const QString& applicationRoot)
{
    const QFileInfo top(folder);
    if (folder.isEmpty() || !top.isAbsolute() || !top.isDir())
        return {QStringLiteral("Choose the data folder of your existing PGN Core."), {}};
    if (top.isSymLink() || top.isJunction())
        return {QStringLiteral("This folder is a link. Choose the real data folder of your PGN Core."), {}};
    const QDir network(testnet ? QDir(folder).filePath("testnet") : folder);
    const QFileInfo wallets(network.filePath("wallets"));
    QStringList names;
    if (wallets.isDir() && !wallets.isSymLink() && !wallets.isJunction()) {
        int visited = 0;
        for (const auto& entry : QDir(wallets.absoluteFilePath()).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            if (++visited > 64) break;
            if (entry.isSymLink() || entry.isJunction()) continue;
            if (QFileInfo(QDir(entry.absoluteFilePath()).filePath("wallet.dat")).isFile()) names.append(entry.fileName());
        }
    }
    if (names.isEmpty())
        return {QStringLiteral("No wallet was found in this folder. Choose the PGN Core data folder, the one that holds "
                               "\"blocks\" and \"wallets\"."), {}};
    if (names.size() > 1)
        return {QStringLiteral("Several wallets are in this folder. Start Horizon first, then open the one you want from Wallet."), {}};
    static const QRegularExpression simple("^[A-Za-z0-9_-]{1,64}$");
    if (!simple.match(names.first()).hasMatch())
        return {QStringLiteral("The wallet in this folder has an unusual name. Start Horizon first, then open it from Wallet."), {}};
    const auto invalid = wallet::validateWalletSetup({QDir::cleanPath(folder), names.first(), true}, applicationRoot);
    return {invalid, invalid.isEmpty() ? names.first() : QString{}};
}

}  // namespace pgn::app
