#pragma once
#include "ui/wallet_core_view.h"
#include "ui/wallet_payees.h"
#include "ui/wallet_widgets.h"
#include <QBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QTimer>
#include <QWidget>
#include <functional>
#include <vector>
class QButtonGroup;
class QLineEdit;
class QTabWidget;
class QTableWidget;
namespace pgn::ui {
class NetworkMetricsHub;
// The displayed wallet: which one it is, then Balances, Send, Receive and History. It is a native Horizon widget tree;
// the separately owned Core, or the protected wallet provider, remains the authority for balances, keys, addresses and
// transactions, reached only through `request`.
class WalletAccountPanel final : public QWidget {
public:
    // light: the Mining wallet (the protected mining key); otherwise the wallet displayed by PGN Core.
    WalletAccountPanel(WalletAccountRequest request, std::function<bool()> ready, NetworkMetricsHub* metrics,
                       bool testnet, bool light, QWidget* parent);
    int pageCount() const;
    void showReceivingSetup();
    void selectProvider(WalletAccountRequest request, std::function<bool()> ready, bool light);
    void resetDisplayedWallet();
    void refreshWallet();
    // Say, beside the PGN Core wallet, that mining rewards are in the other one.
    void setMiningWalletPresent(bool present);
    // Optional: without them their buttons stay hidden.
    std::function<void(const QString& wallet)> onBackup;
    std::function<QString(const QString& wallet)> lastBackup; // empty = none recorded
    std::function<void(const QString& blockHash)> onShowBlock;
    void presentIdentity();
    // Fills the Send form; the user reviews it as any payment.
    void payTo(const QString& address, std::optional<qint64> amount = {});
    static constexpr int HistoryPage = 100; // entries asked at a time; the list itself has no limit
protected:
    void resizeEvent(QResizeEvent*) override;
private:
    QWidget* balancesPage(NetworkMetricsHub*);
    QWidget* sendPage();
    QWidget* receivePage();
    QWidget* historyPage();
    void updateProviderControls();
    void presentInfo(const QJsonObject&);
    void presentBalances(const QJsonObject& mine);
    void readHistory(quint64 generation, int skip, std::vector<QJsonObject> entries);
    void presentHistory();
    void presentHistoryFilter();
    void presentEntry();
    void presentAddresses(const QJsonArray&);
    void showAddress(const QString& address, const QString& label, const QString& state);
    void presentRecipient();
    void resolveRecipient();
    void presentPeople();
    QString walletKey() const;
    QJsonObject withPayee(QJsonObject entry) const;
    QStringList unnamedPayees() const;
    void checkPayment();
    void reviewPayment();
    qint64 keepPayment(const QString& recipient, qint64 amount, std::optional<qint64> fee);
    void openReview(const QString& recipient, qint64 amount, std::optional<qint64> fee, bool estimate, std::function<void()> send);
    void paymentFailed(const QString& error, bool mayHaveLeft, qint64 kept = 0);
    void paymentSent(const QString& txid, qint64 kept, const QString& recipient);
    void answerOfFormer(const QString& txid, const QString& error, qint64 kept);
    static bool neverLeft(const QString& error);
    QString waitingPayment(const QString& recipient) const;
    void matchLostPayments();
    void showSendMessage(const QString& text, const char* role);
    void openWithPassphrase();
    QString walletTitle() const;
    static void showHint(QLabel*, const QString&);

    WalletAccountRequest request_;
    std::function<bool()> ready_;
    const QString unit_;
    const bool testnet_;
    wallet::AddressBook& book_;
    wallet::PaymentJournal& journal_;
    bool light_{}, miningPresent_{};
    // Which wallet this is.
    QLabel *title_{}, *account_{}, *about_{}, *protection_{}, *count_{};
    QPushButton *refresh_{}, *unlock_{}, *lock_{}, *backup_{};
    QTabWidget* tabs_{};
    // Balances
    QLabel* balances_[3]{};
    QLabel *balanceHint_{}, *pendingCaption_{}, *confirmedOnly_{}, *latestEmpty_{};
    QFrame* latest_{};
    struct LatestRow { QLabel *type{}, *when{}, *amount{}; };
    std::vector<LatestRow> latestRows_;
    // Send
    QWidget* send_page_{};
    QLineEdit *recipient_{}, *amount_{};
    QLabel *recipientState_{}, *sendAvailable_{}, *sendMessage_{}, *toFact_{}, *fromFact_{}, *amountFact_{}, *leftFact_{};
    WalletFacts* paymentFacts_{};
    QPushButton *send_{}, *retry_{}, *copySent_{}, *seeSent_{}, *nameSent_{};
    QAction* recipientBadge_{};
    PayeeCompleter* payees_{};
    PayeePanel* people_{};
    QString sentTo_;
    QString sentTransaction_, walletName_;
        bool sending_{}, locked_{};
    QPointer<WalletPaymentReview> review_;
    // Receive
    QWidget* receivePage_{};
    QFrame* newAddress_{};
    QLabel *address_{}, *addressState_{}, *addressesEmpty_{};
    QPushButton *copyAddress_{}, *generate_{};
    QLineEdit* label_{};
    QTableWidget* addresses_{};
    QString shownAddress_;
    WalletContactsPage* contactsPage_{};
    // History
    QWidget* historyPage_{};
    QLabel *historyStatus_{}, *historyEmpty_{};
    QButtonGroup* kinds_{};
    QLineEdit* search_{};
    QTableWidget* transactions_{};
    QPushButton *older_{}, *showBlock_{}, *copyTransaction_{}, *nameEntry_{};
    QFrame* entry_{};
    QLabel *entryType_{}, *entryAmount_{}, *entryName_{};
    WalletFacts* entryFacts_{};
    QLabel *entryState_{}, *entryDate_{}, *entryUtc_{}, *entryLabel_{}, *entryAddress_{}, *entryFee_{}, *entryBlock_{}, *entryId_{};
    std::vector<QJsonObject> entries_;
    QString historyKey_, historyRead_;
    int historyWanted_{HistoryPage};
    bool historyMore_{}, historyShown_{};
    QTimer clock_;
    int pending_{};
    bool asked_{};
    quint64 refreshGeneration_{}, providerGeneration_{};
    qint64 available_{};
};
}
