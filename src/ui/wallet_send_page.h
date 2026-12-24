#pragma once
#include "ui/wallet_address_edit.h"
#include "ui/wallet_balance_motion.h"
#include "ui/wallet_coins.h"
#include "ui/wallet_flow.h"
#include "ui/wallet_payees.h"
#include "ui/wallet_widgets.h"
#include "wallet/payment_plan.h"
#include <QButtonGroup>
#include <QLineEdit>
#include <QPointer>
#include <QElapsedTimer>
#include <QTimer>
#include <QWidget>
#include <optional>
class QBoxLayout;
class QScrollArea;

// The Send page: whom, how much, why, at what fee, and the payment itself. The wallet that pays is reached only through
// the request given to setWallet; changing it closes the review and forgets the form.
namespace pgn::ui {
// What the payer can show or send to the person paid: date, amounts, addresses, transaction. The private note stays out.
QString paymentProof(const wallet::JournalPayment& payment, const QString& unit);

class WalletSendPage final : public QWidget {
public:
    WalletSendPage(wallet::AddressBook& book, wallet::PaymentJournal& journal, const QString& unit, bool testnet, QWidget* parent = nullptr);
    ~WalletSendPage() override;
    int unheardMs = 120000;     // far beyond the time a wallet is given to answer: nothing will come any more
    int lostAfterSeconds = 600; // a busy node can take a payment long after Horizon stopped waiting for its answer
    int askAgainMs = 5000;      // a quote that failed is asked again by itself: the node comes back, or coins arrive
    int secondLookMs = 5000;    // "it never left" is said after two answers, never one
    struct Payer {
        wallet::WalletRequest request;
        QString key, title; // "mining" or "core:NAME"; the name shown in the review
        bool light{}, locked{}, readOnly{};
    };
    void setWallet(const Payer& payer);
    // Which wallet answers changes nothing in the form; only its name, its lock.
    void describe(const QString& key, const QString& title, bool locked, bool readOnly);
    void setAvailable(std::optional<qint64> amount);
    void setSavedPayment(bool pending); // the Mining wallet holds a signed payment without an answer
    void forget();
    void payTo(const QString& address, std::optional<qint64> amount = {});
    void payAgain(const wallet::JournalPayment& payment);
    void presentPeople();
    void redraw(); // the sums are covered or shown again
    // Looks for the payments whose answer was lost; called at each reading of the wallet.
    void lookForLost();
    void finishInterrupted();
    // What became of a payment that had no answer. Never: it is taken off the journal, and the page may fill the form again.
    void askFate(const wallet::JournalPayment& payment, const QList<wallet::PaymentJournal::Seen>& history, std::function<void(wallet::Fate, QString why)> reply);
    void lostFound(); // the history has just shown a payment that had no answer
    void focusFirst();
    // The payments on their way, followed beside the form; shown while there is one.
    void follow(WalletFlowModel::Reading reading);

    std::function<void()> onLeft; // a payment left, or may have: read the wallet again
    std::function<void(const QString& txid)> onSee;
    std::function<void()> onContacts;
    // The passphrase of an encrypted wallet, asked last; replaced in the tests. An empty answer: the user gave up.
    std::function<QString(const QString& problem)> askPassphrase;

protected:
    void resizeEvent(QResizeEvent*) override;

private:
    struct Row {
        QWidget* box{};
        QBoxLayout* line{};
        WalletAddressEdit* address{};
        QLineEdit* amount{};
        QAction* badge{};
        QPushButton *max{}, *remove{};
        QLabel *state{}, *fault{};
    };
    enum class Stage { Editing, Reviewing, Signing, Sending };

    Row* addRow();
    void removeRow(int index);
    void dropRow(int index);
    bool followLink(Row& row, const QString& text);
    void clearForm();
    void begun();
    void presentWay();
    void arrange();
    void nameRows();
    void resolve(Row& row);
    void presentAddress(Row& row);
    void typed(int index);
    void check();
    void presentSummary();
    void setMax(int index);
    qint64 otherAmounts(int except) const;
    std::optional<wallet::PaymentAsk> asked() const; // empty while something is missing or wrong
    void plan();
    void planned(std::optional<wallet::PaymentPlan> plan, const QString& error);
    QString plainError(const QString& error) const;
    void review();
    QString waitingPayment(const QString& recipient, bool covered = false) const;
    void openReview();
    bool journalReady();
    void unwritten();
    void confirmed();
    void passphrase(const QString& problem);
    void sign(bool opened = false); // opened: by the passphrase of this payment
    void sendSigned(const wallet::SignedPayment& payment);
    void sendMining(int attempt);
    void left(const QString& txid);
    void failed(const QString& error);
    void lost(const QString& error);
    void leaves();
    void say(const QString& text, const char* role = "note");
    void presentDetails();
    std::function<QString()> sentWords_; // what was sent, written again when the sums are covered or shown
    void retrySaved();
    void readLowestFee();
    void chooseCoins();
    void useCoins(const QList<WalletCoin>& coins);
    bool current(quint64 generation) const { return generation == generation_; }

    wallet::AddressBook& book_;
    wallet::PaymentJournal& journal_;
    const QString unit_;
    const bool testnet_;
    Payer payer_;
    std::optional<qint64> available_, whole_; // what this payment can take; the whole balance
    QList<WalletCoin> coins_;                 // chosen by hand; empty: PGN Core chooses
    quint64 generation_{}, planGeneration_{};
    Stage stage_{Stage::Editing};
    // From the moment a payment may leave until the screen has said what became of it. An answer cut short (no memory
    // left) must not give the form back full, nor leave the page waiting for ever.
    bool leaving_{}, answered_{};
    quint64 departure_{};
    qint64 kept_{};
    QElapsedTimer leavingFor_;
    bool filling_{}, wantReview_{}, partialMax_{};
    int max_{-1};
    std::optional<wallet::PaymentAsk> plannedAsk_;
    std::optional<wallet::PaymentPlan> plan_;
    QString planError_, planDetails_, sendDetails_; // in our words; as the wallet said it
    std::optional<qint64> lowestFee_; // atoms for 1,000 bytes
    QTimer planClock_;
    QList<Row*> rows_;
    struct Told { WalletRoll* roll{}; QString last; }; // the last figure the wallet gave for this form
    Told feeTold_, totalTold_, leftTold_;
    QHash<QLineEdit*, QString> before_; // what an amount was before the last key

    WalletNotice* lostNotice_{};
    QFrame *form_{}, *summary_{};
    QScrollArea* scroll_{};
    QVBoxLayout* rowsBox_{};
    WalletSendButton* send_{};
    QPushButton *add_{}, *retry_{}, *nameSent_{}, *copySent_{}, *seeSent_{}, *proofSent_{}, *choose_{}, *errorDetails_{}, *copyError_{};
    QLabel *availableText_{}, *message_{}, *feeState_{}, *safe_{}, *errorText_{};
    QLineEdit *note_{}, *fee_{};
    QWidget* feeRow_{};
    QButtonGroup* fees_{};
    WalletFacts* facts_{};
    WalletFlowView* way_{};
    QLabel *from_{}, *to_{}, *amount_{}, *feeFact_{}, *total_{}, *leftAfter_{};
    PayeePanel* people_{};
    QPointer<QDialog> review_, picking_;
    QString sent_, sentTo_;
    QHash<qint64, int> missing_; // how many times the wallet answered that a lost payment is unknown
};
}
