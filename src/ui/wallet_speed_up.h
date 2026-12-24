#pragma once
#include "ui/wallet_widgets.h"
#include "wallet/address_book.h"
#include "wallet/payment_speed_up.h"
#include <QButtonGroup>
#include <QLineEdit>

// "Speed up": a payment that waits for its block takes a higher fee. One window from the first question to the answer: what
// it pays now, what it would pay, the exact total, the confirmation, and what became of it. The wallet is reached only
// through `request`.
namespace pgn::ui {
class WalletSpeedUpDialog final : public QDialog {
public:
    struct Payer {
        wallet::WalletRequest request;
        QString title, unit; // the name of the wallet, as in the review of a payment
        bool testnet{};
        std::function<bool()> locked;
        std::function<QString(const QString& problem)> askPassphrase; // an empty answer: the user gave up
    };
    WalletSpeedUpDialog(const Payer& payer, const QString& txid, const wallet::AddressBook& book, wallet::PaymentJournal& journal, QWidget* parent);
    // Another version left, or may have: read the wallet again. The transaction is empty when nobody knows yet.
    std::function<void(const QString& txid)> onLeft;
    static constexpr int DelaySeconds = 3; // as in the review of a payment
    void reject() override;

private:
    enum class Stage { Reading, Choosing, Leaving, Over };
    void waiting(const wallet::WaitingPayment& payment);
    void check(bool keepWords = false); // the fee asked, and its price if it can be paid
    void quote(std::optional<qint64> rate);
    void present();
    void confirmed();
    void passphrase(const QString& problem);
    void sign();
    void send(const wallet::SignedPayment& payment, qint64 fee);
    void refused(const QString& error, bool samePlan = false);
    void over(const QString& text, const char* role);
    std::optional<qint64> askedRate() const; // of the fee typed; empty while it is not right
    void say(const QString& text, const char* role = "note");
    QString money(qint64 value) const { return wallet::formatAtomicPgn(value) + " " + payer_.unit; }
    static QString plain(const QString& error);

    const Payer payer_;
    const QString txid_;
    const wallet::AddressBook& book_;
    wallet::PaymentJournal& journal_;
    std::optional<wallet::WaitingPayment> payment_;
    std::optional<wallet::PaymentPlan> plan_;
    Stage stage_{Stage::Reading};
    quint64 turn_{}; // an answer to an older question is not shown
    bool asking_{}, opened_{}; // opened_: by the passphrase of this payment
    int left_{DelaySeconds};
    QTimer clock_, typing_;
    QVBoxLayout* people_{};
    QWidget* choice_{};
    QButtonGroup* fees_{};
    QLineEdit* rate_{};
    WalletFacts* facts_{};
    QLabel *amount_{}, *before_{}, *after_{}, *more_{}, *totalBefore_{}, *total_{}, *rateState_{}, *message_{};
    QPushButton *cancel_{}, *send_{};
};
}
