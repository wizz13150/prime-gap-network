#pragma once
// The passphrase of a PGN Core wallet: set it the first time, or change it. Core does the work and keeps nothing else than
// the encrypted keys; Horizon keeps the words only as long as its request takes, and writes them nowhere.
#include "ui/wallet_protection_motion.h"
#include "ui/wallet_widgets.h"

#include <QCheckBox>
#include <QDialog>
#include <QJsonArray>
#include <QJsonValue>
#include <QLineEdit>
#include <QRandomGenerator>

namespace pgn::ui {
class WalletPassphraseDialog final : public QDialog {
public:
    using Request = std::function<void(const QString& method, const QJsonArray& args, std::function<void(QJsonValue, QString)>)>;
    static constexpr int Least = 8, Good = 15; // a stolen file can be tried at will: length is what holds (NIST SP 800-63B)
    // `backUp` opens the backup window: the copies made before hold neither the passphrase nor the new addresses.
    WalletPassphraseDialog(Request request, const QString& wallet, bool change, std::function<void()> done, std::function<void()> backUp, QWidget* parent)
        : QDialog(parent), request_(std::move(request)), done_(std::move(done)), backUp_(std::move(backUp)), change_(change)
    {
        setObjectName("pgn-wallet-passphrase");
        setAttribute(Qt::WA_DeleteOnClose);
        setModal(true);
        setFixedWidth(560);
        setWindowTitle(change ? "Change the passphrase" : "Set a passphrase");
        setStyleSheet(walletDialogStyle());
        auto* box = new QVBoxLayout(this);
        box->setContentsMargins(24, 20, 24, 18);
        box->setSpacing(10);
        box->setSizeConstraint(QLayout::SetFixedSize);
        title_ = walletDialogTitle((change ? "Change the passphrase of “" : "Set a passphrase for “") + wallet + "”");
        box->addWidget(title_);
        says_ = walletLabel(change ? QString("The new one replaces the old one in this wallet. A copy made before still opens with the passphrase it had then.")
                                   : QString("It will be asked before this wallet sends coins. Receiving and mining don't need it."));
        says_->setFixedWidth(512);
        box->addWidget(says_);
        fields_ = new QWidget;
        fields_->setProperty("walletPlain", true);
        auto* grid = new QGridLayout(fields_);
        grid->setContentsMargins(0, 4, 0, 0);
        grid->setHorizontalSpacing(12);
        grid->setVerticalSpacing(8);
        const auto field = [&](const QString& caption, const char* name) {
            auto* line = new QLineEdit;
            line->setObjectName(name);
            line->setAccessibleName(caption);
            line->setEchoMode(QLineEdit::Password);
            line->setMaxLength(1024);
            line->setMinimumHeight(30);
            const int row = grid->rowCount();
            grid->addWidget(walletLabel(caption, "quiet"), row, 0);
            grid->addWidget(line, row, 1);
            lines_.append(line);
            connect(line, &QLineEdit::textEdited, this, [this] { present(); });
            return line;
        };
        grid->setColumnStretch(1, 1);
        if (change) now_ = field("Today's passphrase", "pgn-wallet-passphrase-now");
        next_ = field("New passphrase", "pgn-wallet-passphrase-new");
        again_ = field("Type it again", "pgn-wallet-passphrase-again");
        auto* under = new QHBoxLayout;
        auto* show = new QCheckBox("Show what I type");
        connect(show, &QCheckBox::toggled, this, [this](bool shown) { for (auto* line : lines_) line->setEchoMode(shown ? QLineEdit::Normal : QLineEdit::Password); });
        auto* offer = new QPushButton("Make one for me");
        offer->setObjectName("pgn-wallet-passphrase-make");
        offer->setProperty("walletRole", "link");
        offer->setCursor(Qt::PointingHandCursor);
        connect(offer, &QPushButton::clicked, this, [this, show] {
            show->setChecked(true);
            next_->setText(made());
            again_->clear();
            again_->setFocus();
            present();
        });
        under->addWidget(show);
        under->addStretch();
        under->addWidget(offer);
        grid->addLayout(under, grid->rowCount(), 1);
        box->addWidget(fields_);
        length_ = walletLabel(QString(), "quiet");
        length_->setObjectName("pgn-wallet-passphrase-length");
        length_->setMinimumHeight(20);
        box->addWidget(length_);
        lose_ = walletLabel("<b>Nobody can give it back to you.</b> Without it, the coins of this wallet are lost, even with a backup. Write it down and keep it away from this computer.", "note");
        lose_->setFixedWidth(512);
        box->addWidget(lose_);
        auto* row = new QHBoxLayout;
        row->addStretch();
        close_ = new QPushButton("Cancel");
        go_ = new QPushButton(change ? "Change it" : "Set the passphrase");
        go_->setObjectName("pgn-wallet-passphrase-go");
        dressDialogButton(close_);
        dressDialogButton(go_, DialogButton::Primary);
        row->addWidget(close_);
        row->addWidget(go_);
        box->addLayout(row);
        connect(close_, &QPushButton::clicked, this, &QDialog::reject);
        connect(go_, &QPushButton::clicked, this, [this] { finished_ ? backUpNow() : apply(); });
        present();
        lines_.first()->setFocus();
    }
    ~WalletPassphraseDialog() override { forget(); }
    // Closing can't stop what Core has begun; the window waits for its answer instead.
    void reject() override { if (!busy_) QDialog::reject(); }

private:
    // Twenty letters and digits that can't be taken for one another, drawn by the system: 99 bits.
    static QString made()
    {
        static const QString letters = QStringLiteral("abcdefghjkmnpqrstuvwxyz23456789");
        QString out;
        for (int i = 0; i < 20; ++i) {
            if (i && i % 5 == 0) out += '-';
            out += letters[QRandomGenerator::system()->bounded(int(letters.size()))];
        }
        return out;
    }
    void say(const QString& text, const char* role) { setWalletRole(length_, role); length_->setText(text); }
    void present()
    {
        const auto length = next_->text().size();
        const bool same = next_->text() == again_->text();
        if (!length) say(QString("Several words that don't belong together are easy to remember and hard to guess."), "quiet");
        else if (length < Least) say(QString("Too short: %1 characters at least.").arg(Least), "attention");
        else if (!again_->text().isEmpty() && !same) say("The two are not the same yet.", "attention");
        else if (length < Good) say(QString("Short. %1 characters or more hold much better if the file is stolen.").arg(Good), "attention");
        else say(same ? "Good length, and the two are the same." : "Good length.", "good");
        go_->setEnabled(!busy_ && length >= Least && same && (!now_ || !now_->text().isEmpty()));
    }
    void apply()
    {
        busy_ = true;
        fields_->setEnabled(false);
        go_->setEnabled(false);
        close_->setEnabled(false);
        say("PGN Core is encrypting this wallet\u2026", "value");
        QJsonArray words;
        if (now_) words.append(now_->text());
        words.append(next_->text());
        const QPointer<WalletPassphraseDialog> self(this);
        request_(change_ ? "walletpassphrasechange" : "encryptwallet", words, [self](QJsonValue, QString error) {
            if (!self) return;
            self->busy_ = false;
            self->close_->setEnabled(true);
            if (!error.isEmpty()) {
                self->fields_->setEnabled(true);
                self->present();
                self->say(error.contains("incorrect") ? QString("Today's passphrase is not this one.") : error, "attention");
                if (self->now_) { self->now_->setFocus(); self->now_->selectAll(); }
                return;
            }
            self->succeed();
        });
    }
    void succeed()
    {
        finished_ = true;
        forget();
        fields_->hide();
        title_->setText(change_ ? "The passphrase is changed" : "This wallet has its passphrase");
        says_->setText(change_ ? "The new one is asked from now on. This wallet is as open or closed as it was before."
                               : "The wallet is locked: its passphrase is asked before it sends. Mining and receiving go on.");
        length_->hide();
        lose_->setText(change_ ? "<b>Make a new backup now.</b> The copies you have open with the old passphrase only."
                               : "<b>Make a new backup now.</b> The copies you have don't hold the addresses this wallet uses from today, and anyone who gets one can spend its older coins.");
        close_->setText("Later");
        go_->setText("Back up wallet\u2026");
        go_->setEnabled(bool(backUp_));
        go_->setFocus();
        setProperty("pgn_wallet_passphrase_set", true);
        if (done_) done_();
    }
    void backUpNow()
    {
        const auto next = backUp_;
        accept();
        if (next) next();
    }
    void forget() { for (auto* line : lines_) line->setText(QString(line->text().size(), QChar(0))), line->clear(); }

    Request request_;
    std::function<void()> done_, backUp_;
    bool change_{}, busy_{}, finished_{};
    QWidget* fields_{};
    QList<QLineEdit*> lines_;
    QLineEdit *now_{}, *next_{}, *again_{};
    QLabel *title_{}, *says_{}, *length_{}, *lose_{};
    QPushButton *close_{}, *go_{};
};
}
