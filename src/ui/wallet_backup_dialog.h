#pragma once
#include "ui/wallet_protection_motion.h"
#include "ui/wallet_widgets.h"
#include "wallet/wallet_backup.h"
#include <QDesktopServices>
#include <QFileDialog>
#include <QLocale>
#include <QStandardPaths>
#include <QUrl>

namespace pgn::ui {
// Everything the backup window needs from the wallet that is open in Core. Nothing here can read a key.
struct WalletBackupService {
    using Reply = std::function<void(QJsonValue, QString)>;
    std::function<void(const QString& wallet, Reply)> read;                      // getwalletinfo of that wallet
    // CoreRuntime::backupWallet. `written` tells that Core has answered and that Horizon now reads the copy.
    std::function<void(const QString& wallet, const QString& file, Reply, std::function<void()> written)> save;
    QString chain;             // "main" or "test"
    bool miningWallet{};       // this Horizon also has a Mining wallet
    std::function<void()> saved;                                                 // the "last backup" line reads again
    std::function<QString(QWidget*, const QString& suggested)> choose;           // tests; empty = the system's window
};

// Back up wallet… for a PGN Core wallet: says which wallet, what the file holds, what it does not hold and who could
// use it; then Core writes the copy and Horizon checks it (Bitcoin Core GUI "Backup Wallet", with the warnings its
// RPC documentation gives and the check Sparrow asks of its users).
class WalletBackupDialog final : public QDialog {
public:
    WalletBackupDialog(WalletBackupService service, QString wallet, QWidget* parent)
        : QDialog(parent), service_(std::move(service)), wallet_(std::move(wallet))
    {
        setObjectName("pgn-wallet-backup");
        setAttribute(Qt::WA_DeleteOnClose);
        setModal(true);
        setFixedWidth(600);
        setWindowTitle("Back up wallet");
        setStyleSheet("QDialog{background:#04161b;}" + WalletPanelStyle());
        auto* box = new QVBoxLayout(this);
        box->setContentsMargins(24, 20, 24, 18);
        box->setSpacing(10);
        box->setSizeConstraint(QLayout::SetFixedSize);
        const auto shown = wallet_.isEmpty() ? QStringLiteral("(default wallet)") : QFileInfo(wallet_).fileName();
        title_ = walletLabel("Back up “" + shown + "”");
        title_->setObjectName("pgn-wallet-backup-title");
        title_->setTextFormat(Qt::PlainText);
        title_->setStyleSheet("font:600 16px 'Segoe UI';color:#e8fffb;");
        title_->setFixedWidth(552);
        box->addWidget(title_);
        picture_ = new WalletCopyPicture;
        box->addWidget(picture_);
        facts_ = new WalletFacts(84);
        auto* name = facts_->add("Wallet", "PGN Core wallet · " + shown);
        name->setTextFormat(Qt::PlainText);
        facts_->add("Network", service_.chain == "main" ? "Mainnet" : "Testnet");
        contains_ = facts_->add("Contains", "Reading this wallet…");
        box->addWidget(facts_);
        mining_ = walletLabel("<b>Your Mining wallet is not in this file.</b> Mining rewards can't be restored from it.", "note");
        mining_->setObjectName("pgn-wallet-backup-mining");
        mining_->setVisible(service_.miningWallet);
        box->addWidget(mining_);
        protection_ = walletLabel({}, "note");
        protection_->setObjectName("pgn-wallet-backup-protection");
        protection_->hide();
        box->addWidget(protection_);
        advice_ = walletLabel("Save it on another drive or computer. Make a new backup after you import a key or encrypt the wallet: an older file wouldn't have the new keys.");
        advice_->setObjectName("pgn-wallet-backup-advice");
        box->addWidget(advice_);
        // Core opens a wallet from its folder, not from a loose file: the way back is said while the user is here.
        reuse_ = walletLabel("To use this copy later, on this computer or on another: Manage wallets › Open another wallet… › Restore from a backup….");
        reuse_->setObjectName("pgn-wallet-backup-reuse");
        reuse_->hide();
        result_ = new WalletFacts(84);
        file_ = result_->add("File");
        file_->setObjectName("pgn-wallet-backup-file");
        file_->setTextFormat(Qt::PlainText);
        size_ = result_->add("Size");
        result_->hide();
        box->addWidget(result_);
        box->addWidget(reuse_);
        status_ = walletLabel({}, "attention");
        status_->setObjectName("pgn-wallet-backup-status");
        status_->setTextFormat(Qt::PlainText);
        status_->hide();
        box->addWidget(status_);
        auto* row = new QHBoxLayout;
        folder_ = new QPushButton("Open folder");
        folder_->hide();
        row->addWidget(folder_);
        row->addStretch();
        close_ = new QPushButton("Cancel");
        close_->setObjectName("pgn-wallet-backup-close");
        go_ = new QPushButton("Choose where to save…");
        go_->setObjectName("pgn-wallet-backup-save");
        go_->setProperty("pgn_primary", true);
        go_->setEnabled(false);
        row->addWidget(close_);
        row->addWidget(go_);
        box->addLayout(row);
        connect(close_, &QPushButton::clicked, this, &QDialog::reject);
        connect(go_, &QPushButton::clicked, this, [this] { choose(); });
        connect(folder_, &QPushButton::clicked, this, [this] {
            QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(saved_).absolutePath()));
        });
        const QPointer<WalletBackupDialog> self(this);
        service_.read(wallet_, [self](QJsonValue value, QString error) { if (self) self->present(value.toObject(), error); });
    }
    // Closing the window can't stop a copy Core has begun; it waits for the answer instead.
    void reject() override { if (!busy_) QDialog::reject(); }
private:
    void present(const QJsonObject& info, const QString& error)
    {
        if (!error.isEmpty()) {
            contains_->setText("—");
            say(error);
            return;
        }
        const bool keys = info.value("private_keys_enabled").toBool(true), encrypted = info.contains("unlocked_until");
        contains_->setText(keys ? "Its private keys, addresses, labels and history"
                                : "The addresses it watches, their labels and history. No private key: it can't spend.");
        setWalletRole(protection_, encrypted || !keys ? "note-good" : "note");
        protection_->setText(encrypted ? "<b>This wallet is encrypted.</b> The file asks for the passphrase it has today: without it, the coins are lost."
                                       : "<b>This wallet isn't encrypted.</b> Anyone who gets this file can spend its coins.");
        protection_->setVisible(keys);
        go_->setEnabled(true);
        go_->setFocus();
    }
    void choose()
    {
        const auto folder = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
        const auto suggested = QDir(folder.isEmpty() ? QDir::homePath() : folder)
                                   .filePath(wallet::walletBackupFileName(wallet_, service_.chain, QDateTime::currentDateTime()));
        const QPointer<WalletBackupDialog> self(this);
        auto file = service_.choose ? service_.choose(this, suggested)
                                    : QFileDialog::getSaveFileName(this, "Save the wallet backup", suggested,
                                                                   "Wallet backup (*.dat)", nullptr, QFileDialog::DontConfirmOverwrite);
        if (!self || file.isEmpty()) return;
        if (QFileInfo(file).suffix().isEmpty()) file += ".dat";
        busy_ = true;
        go_->setEnabled(false);
        close_->setEnabled(false);
        setWalletRole(status_, "value");
        say("PGN Core is writing the copy, then Horizon checks it…", false);
        picture_->tell(WalletCopyPicture::State::Writing);
        service_.save(wallet_, file, [self](QJsonValue value, QString failure) {
            if (!self) return;
            self->busy_ = false;
            self->close_->setEnabled(true);
            if (failure.isEmpty()) self->done(value.toObject());
            else { self->go_->setEnabled(true); self->picture_->tell(WalletCopyPicture::State::Failed); self->say(failure); }
        }, [self] {
            if (!self || !self->busy_) return;
            self->say("PGN Core wrote the copy. Horizon opens it and checks it…", false);
            self->picture_->tell(WalletCopyPicture::State::Checking);
        });
    }
    void done(const QJsonObject& copy)
    {
        saved_ = copy.value("file").toString();
        title_->setText("Backup saved");
        picture_->tell(WalletCopyPicture::State::Saved);
        facts_->hide();
        file_->setText(QDir::toNativeSeparators(saved_));
        size_->setText(QLocale(QLocale::English).formattedDataSize(copy.value("size").toInteger()));
        result_->show();
        status_->hide();
        advice_->setText(copy.value("same_drive").toBool()
                ? "PGN Core wrote the file, and Horizon opened the copy and checked its structure. <b>It is on the same drive as the wallet:</b> copy it to another drive, or one failure takes both."
                : "PGN Core wrote the file, and Horizon opened the copy and checked its structure.");
        setWalletRole(advice_, copy.value("same_drive").toBool() ? "note" : "note-good");
        reuse_->show();
        go_->hide();
        folder_->show();
        close_->setText("Done");
        close_->setFocus();
        setProperty("pgn_wallet_backup_saved", saved_);
        if (service_.saved) service_.saved();
    }
    void say(const QString& text, bool problem = true)
    {
        if (problem) setWalletRole(status_, "attention");
        status_->setText(text);
        status_->show();
    }
    WalletBackupService service_;
    QString wallet_, saved_;
    WalletFacts *facts_{}, *result_{};
    QLabel *title_{}, *contains_{}, *mining_{}, *protection_{}, *advice_{}, *reuse_{}, *status_{}, *file_{}, *size_{};
    QPushButton *folder_{}, *close_{}, *go_{};
    WalletCopyPicture* picture_{};
    bool busy_{};
};
}
