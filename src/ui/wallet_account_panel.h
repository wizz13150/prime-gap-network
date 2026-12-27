#pragma once
#include "ui/node_presence.h"
#include "ui/wallet_balance_motion.h"
#include "ui/wallet_core_view.h"
#include "ui/wallet_earnings.h"
#include "ui/wallet_export_card.h"
#include "ui/wallet_flow.h"
#include "ui/table_pager.h"
#include "ui/wallet_history_index.h"
#include "ui/wallet_history_tools.h"
#include "ui/wallet_passphrase_dialog.h"
#include "ui/wallet_protection_motion.h"
#include "ui/wallet_request_motion.h"
#include "ui/wallet_send_page.h"
#include "ui/wallet_speed_up.h"
#include "ui/wallet_widgets.h"
#include <QBoxLayout>
#include <QComboBox>
#include <QDateEdit>
#include <QHash>
#include <limits>
#include <memory>
#include <optional>
#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QElapsedTimer>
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
    void showTransaction(const QString& txid);
    std::function<void(bool reset)> onAccountReading;
    const std::optional<QJsonObject>& displayedSums() const { return sums_; }
    const std::shared_ptr<const WalletHistoryList>& displayedHistory() const { return list_; }
    const QString& unit() const { return unit_; }
    bool amountsHidden() const { return walletAmountsHidden(); }
    void selectProvider(WalletAccountRequest request, std::function<bool()> ready, bool light);
    void resetDisplayedWallet();
    void refreshWallet();
    const QStringList& walletScripts() const { return scripts_; } // of the wallet on screen
    std::function<bool()> watched; // read while another page shows this wallet
    // Say, beside the PGN Core wallet, that mining rewards are in the other one.
    void setMiningWalletPresent(bool present);
    // Optional: without them their buttons stay hidden.
    std::function<void(const QString& wallet)> onBackup;
    std::function<QString(const QString& wallet)> lastBackup; // empty = none recorded
    std::function<void(const QString& blockHash)> onShowBlock;
    WalletEarningsPage* earnings() const { return earnings_; }
    std::function<QString()> chooseExport; // the file to write; replaced in the tests
    void presentIdentity();
    // Fills the Send form; the user reviews it as any payment.
    void payTo(const QString& address, std::optional<qint64> amount = {});
    static constexpr int WholeHistory = std::numeric_limits<int>::max() / 2;
    static constexpr int HistoryRows = 50;          // lines on a page of the table
    static constexpr qsizetype HistoryAtOnce = 300; // up to there the window does it itself, without being felt
    static constexpr int HistoryPage = 100; // entries asked at a time; the list itself has no limit
protected:
    void resizeEvent(QResizeEvent*) override;
private:
    QStringList scripts_;
    QWidget* balancesPage(NetworkMetricsHub*);
    void createSendPage();
    QWidget* receivePage();
    QWidget* historyPage();
    void updateProviderControls();
    void presentInfo(const QJsonObject&);
    void presentBalances(const QJsonObject& mine);
    void drawBalances();
    void hideAmounts(bool hidden);
    WalletNotice* news_{};
    QHash<QString, bool> leaving_; // payments sent, and whether they waited for their block at the last reading
    // One reading of the history, page after page, after the entries of `base`. joining: it stops at the entries already
    // known, when they are deep.
    struct HistoryReading { std::shared_ptr<const WalletHistoryRead> base; QList<QJsonArray> pages; int skip{}; bool joining{}; qsizetype count{}; quint64 turn{}; };
    void startHistory(quint64 generation, HistoryReading reading); // instead of the one on its way, whose answers are not listened to any more
    void readHistory(quint64 generation, std::shared_ptr<HistoryReading> reading);
    void readOlder(int wanted);
    void historyFailed(const QString& why);
    void historyDone(const std::shared_ptr<const WalletHistoryRead>& read, int skip, bool more);
    void presentHistory();       // the entries, the names or the notes changed
    void presentHistoryFilter(); // what is asked of them changed
    WalletHistoryQuery historyQuery() const;
    // The answer to a question asked before the last one, or for another wallet, is never shown.
    struct HistoryAnswer { std::shared_ptr<const WalletHistoryList> list; std::shared_ptr<const WalletHistoryFound> found; };
    void historyAnswered(quint64 turn, quint64 listTurn, const HistoryAnswer& answer);
    void presentLatest();
    void presentPage();
    void presentDays(const std::vector<const WalletHistoryRow*>& shown);
    void writeHistory(const QString& path);
    void readWholeHistory();
    void exportHistory();
    void saveNote();
    void speedUp();
    bool followReplaced(const QList<WalletHistoryRead::Follow>& follows);
    QJsonObject chosenEntry() const;
    std::optional<wallet::JournalPayment> chosenPayment() const;
    std::optional<wallet::JournalPayment> chosenProof() const; // the same, when it is certain
    std::optional<wallet::JournalPayment> paymentTold(const QJsonObject& entry) const;
    QList<wallet::Receipt> receipts(qint64 since) const;
    void presentEntry();
    void presentAddresses(const QJsonArray&);
    void presentRequests();
    void askPayment();
    std::optional<wallet::PaymentRequest> chosenRequest() const;
    void showAddress(const QString& address, const QString& label, const QString& state);
    QString walletKey() const;
    QJsonObject withPayee(QJsonObject entry) const;
    QStringList unnamedPayees() const;
    bool matchLostPayments();
    void presentFlow();
    void askSeen();
    QList<wallet::PaymentJournal::Seen> paymentsSeen(bool all = false) const;
    void presentUnanswered();
    void presentNews();
    void letEarningsOpen();
    std::function<QString()> paymentWords(const QString& txid) const;
    void lookedAtHistory();
    void askUnanswered(const wallet::JournalPayment& payment);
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
    QLabel *title_{}, *account_{}, *about_{}, *count_{};
    WalletLockChip* protection_{};
    QPushButton *refresh_{}, *unlock_{}, *lock_{}, *passphrase_{}, *backup_{};
    QTabWidget* tabs_{};
    // Balances
    QLabel* balances_[3]{};
    WalletRoll* rolls_[3]{};
    std::optional<qint64> drawn_[3]; // the sums on screen; none before the first reading
    WalletBalanceCause* cause_{};
    QLabel *balanceHint_{}, *pendingCaption_{}, *immatureCaption_{}, *confirmedOnly_{}, *latestEmpty_{};
    QPushButton *hide_{}, *earned_{};
    WalletEarningsPage* earnings_{};
    void presentScripts();
    std::optional<QJsonObject> sums_; // as last read
    QFrame* latest_{};
    struct LatestRow { QLabel *type{}, *when{}, *amount{}; QList<WalletRoll*> rolls; QString identity; };
    std::vector<LatestRow> latestRows_;
    WalletSendPage* sendPage_{};
    QString walletName_;
    bool locked_{}, readOnly_{}, encrypted_{};
    // Receive
    QWidget* receivePage_{};
    QFrame* newAddress_{};
    QLabel *address_{}, *addressState_{}, *addressesEmpty_{};
    QPushButton *copyAddress_{}, *generate_{};
    QLineEdit* label_{};
    QTableWidget* addresses_{};
    // Coins asked to somebody, and whether they came.
    QTableWidget* requests_{};
    WalletRequestDelegate* requestAmounts_{};
    QButtonGroup* lists_{};
    QWidget* requestTools_{};
    QLineEdit *askAmount_{}, *askNote_{};
    QPushButton *copyLink_{}, *proveAddress_{};
    QLabel* requestState_{};
    std::function<QString()> requestWords_; // written again when the sums are covered or shown
    QHash<qint64, int> paidBefore_; // to say once that a request is paid (1), then that it is in a block (2)
    QString shownAddress_;
    WalletContactsPage* contactsPage_{};
    // History
    QWidget* historyPage_{};
    QLabel *historyStatus_{}, *historyEmpty_{};
    QPushButton* historyReceive_{}; // an empty wallet starts by its address
    WalletNotice* unanswered_{};
    qint64 unansweredShown_{};
    QButtonGroup* kinds_{};
    QLineEdit *search_{}, *entryNote_{};
    QComboBox* period_{};
    QDateEdit *from_{}, *to_{};
    QString exportTo_; // waits for the end of the reading
    QString noteOf_;   // the transaction whose note is on screen
    QPushButton *export_{}, *payAgain_{}, *copyProof_{}, *speedUp_{};
    QPointer<QDialog> speeding_; // belongs to the wallet it was opened for
    QString showNext_;           // a transaction to choose in the list as soon as it is read
    QTableWidget* transactions_{};
    WalletDayDelegate* states_{};
    QPushButton *older_{}, *showBlock_{}, *copyTransaction_{}, *nameEntry_{};
    QFrame* entry_{};
    QLabel *entryType_{}, *entryAmount_{}, *entryName_{};
    WalletFacts* entryFacts_{};
    QLabel *entryState_{}, *entryDate_{}, *entryUtc_{}, *entryLabel_{}, *entryAddress_{}, *entryFee_{}, *entryBlock_{}, *entryId_{};
    // What Core said, the lines it makes, and those that answer the filters: made on another thread when they are many.
    std::shared_ptr<const WalletHistoryRead> read_;
    std::shared_ptr<const WalletHistoryList> list_;
    std::shared_ptr<const WalletHistoryFound> found_;
    quint64 historyTurn_{}, foundTurn_{}, listTurn_{}, listMade_{};
    bool working_{}, writing_{};
    WalletExportCard* exported_{};
    WalletOutline* made_{}; // round an address that has just been created
    TablePager* pager_{};
    int page_{}, sortColumn_{};
    bool sortUp_{};
    int olderFrom_{-1};         // the first of the older entries being read: its page is shown then
    QString seek_;              // a transaction to choose in the list
    QString chosenIdentity_; // the entry on screen
    WalletFlowView* flow_{};
    QHash<QString, bool> seen_; // payments of this wallet that another node has asked for
    QSet<QString> asking_;
    QSet<QString> held_; // payments this node has held while they waited for their block
    QHash<QString, int> missing_; // readings in a row where the node no longer held a payment it had held
    QString historyKey_, historyRead_;
    QElapsedTimer heard_; // since the wallet was last asked something
    int historyWanted_{HistoryPage}, historyHave_{}; // asked for; really read, without a page missing
    bool historyMore_{}, historyShown_{};
    QTimer clock_;
    int pending_{};
    bool asked_{};
    // Nothing turns for a node that is not there, and nothing turns for ever.
    NodePresence node_;
    QString nodeTrouble();
    quint64 refreshGeneration_{}, providerGeneration_{}, historyReading_{};
    bool readingHistory_{};
};
}
