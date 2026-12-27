#include "ui/wallet_account_panel.h"
#include "ui/loading_outline.h"
#include "ui/network_metrics_view.h"
#include "ui/refresh_button.h"
#include "ui/render/chart_chip.h"
#include "ui/tab_pages.h"
#include "ui/wallet_history_tools.h"
#include "ui/wallet_message_dialog.h"
#include "wallet/currency_units.h"
#include "wallet/payment_link.h"
#include <QButtonGroup>
#include <QCryptographicHash>
#include <QDir>
#include <QFileDialog>
#include <QHeaderView>
#include <QInputDialog>
#include <QLineEdit>
#include <QSet>
#include <QStandardPaths>
#include <QTabBar>
#include <QTabWidget>
#include <QTableWidget>
#include <algorithm>
#include <limits>
#include <memory>

namespace pgn::ui {
namespace {
const QString Reading = QStringLiteral("Reading the wallet…");

QLabel* emptyState(const char* name)
{
    auto* label = new QLabel(Reading);
    label->setObjectName(name);
    label->setStyleSheet(WalletHintStyle());
    label->setWordWrap(true);
    return label;
}
// A node that answers too late is said in plain words; its own refusals keep their reason.
QString immatureTip()
{
    const int needed = walletRewardConfirmations();
    const auto last = needed % 10 == 1 && needed != 11 ? QStringLiteral("%1st") : QStringLiteral("%1th");
    return QStringLiteral("Mining rewards the network has not released yet: a reward can be spent from its %1 confirmation.").arg(last.arg(needed));
}
QString saidPlainly(const QString& error) { return error.contains("Core RPC read failed") ? NodePresence::plain(error) : error; }
// Horizon's own addresses serve its features; they are never proposed to be paid on.
// The names that CoreRuntime (chat, public name) and the engine (horizon_local_runtime.py, horizon_network_worker.py)
// give to the addresses they make. A name typed by the user is never one of them for starting alike.
bool internalLabel(const QString& label)
{
    static const QStringList own{"Horizon Social", "Horizon Public Name", "Horizon miner", "Horizon audit", "Horizon normal CPU mining"};
    return own.contains(label) || label.startsWith(QStringLiteral("Horizon mining GPU-"), Qt::CaseInsensitive);
}

}

WalletAccountPanel::WalletAccountPanel(WalletAccountRequest request, std::function<bool()> ready, NetworkMetricsHub* metrics,
                                       bool testnet, bool light, QWidget* parent)
    : QWidget(parent), request_(std::move(request)), ready_(std::move(ready)),
      unit_(pgn::wallet::currencyTicker(testnet)), testnet_(testnet), book_(wallet::AddressBook::shared(testnet)),
      journal_(wallet::PaymentJournal::shared(testnet)), light_(light)
{
    setObjectName("pgn-wallet-account");
    setStyleSheet(WalletPanelStyle());
    auto* box = new QVBoxLayout(this);
    box->setContentsMargins(20, 4, 20, 8);
    box->setSpacing(6);

    // Which wallet is on screen, always, above every page: its name, its network, how it is protected.
    auto* identity = new QHBoxLayout;
    identity->setSpacing(8);
    auto* names = new QVBoxLayout;
    names->setSpacing(3);
    auto* line = new QHBoxLayout;
    line->setSpacing(8);
    title_ = new QLabel;
    title_->setObjectName("pgn-wallet-title");
    title_->setTextFormat(Qt::PlainText);
    title_->setStyleSheet("font:600 16px 'Segoe UI';color:#e8fffb;");
    line->addWidget(title_);
    auto* network = new QLabel(testnet_ ? "Testnet" : "Mainnet");
    network->setProperty("walletRole", "chip");
    line->addWidget(network);
    protection_ = new WalletLockChip;
    protection_->setObjectName("pgn-wallet-protection");
    line->addWidget(protection_);
    count_ = new QLabel;
    count_->setProperty("walletRole", "chip");
    line->addWidget(count_);
    line->addStretch();
    names->addLayout(line);
    about_ = walletLabel({}, "quiet");
    about_->setObjectName("pgn-wallet-about");
    names->addWidget(about_);
    account_ = walletLabel("Reading the verified wallet…");
    account_->setObjectName("pgn-wallet-account-status");
    names->addWidget(account_);
    identity->addLayout(names, 1);
    unlock_ = new QPushButton("Unlock…");
    unlock_->setObjectName("pgn-wallet-unlock");
    lock_ = new QPushButton("Lock wallet");
    lock_->setObjectName("pgn-wallet-lock");
    passphrase_ = new QPushButton;
    passphrase_->setObjectName("pgn-wallet-passphrase-open");
    passphrase_->hide();
    backup_ = new QPushButton("Back up wallet…");
    backup_->setObjectName("pgn-wallet-back-up");
    backup_->setToolTip("Save a copy of this PGN Core wallet to a file.");
    refresh_ = new QPushButton("Refresh");
    refresh_->setObjectName("pgn-wallet-refresh");
    refresh_->setToolTip("Read this wallet again.");
    dressRefreshButton(refresh_);
    for (auto* button : {unlock_, lock_, passphrase_, backup_, refresh_}) identity->addWidget(button, 0, Qt::AlignVCenter);
    box->addLayout(identity);

    tabs_ = new QTabWidget(this);
    tabs_->addTab(balancesPage(metrics), "Balances");
    createSendPage();
    tabs_->addTab(sendPage_, "Send");
    tabs_->addTab(receivePage(), "Receive");
    contactsPage_ = new WalletContactsPage(book_);
    contactsPage_->setUnit(unit_);
    contactsPage_->onPay = [this](const QString& address) { payTo(address); };
    contactsPage_->onSee = [this](const QString& address) {
        kinds_->button(0)->click();
        period_->setCurrentIndex(0);
        search_->setText(address);
        search_->setCursorPosition(0); // the start of an address is what one recognises
        tabs_->setCurrentWidget(historyPage_);
    };
    contactsPage_->paid = [this](const QString& address) { return journal_.paid(wallet::checkAddress(address, testnet_).script); };
    contactsPage_->unnamed = [this] { return unnamedPayees(); };
    // A swindler imitates an address already paid as well as a contact, or the user's own.
    book_.alsoCompare(this, [this] {
        QList<wallet::AddressBook::Likeness> known;
        for (const auto& address : journal_.addresses()) known.append({"one you have paid", address});
        for (int i = 0; addresses_ && i < addresses_->rowCount(); ++i) if (const auto* item = addresses_->item(i, 1)) known.append({"your own", item->text()});
        return known;
    });
    contactsPage_->onReceive = [this] { tabs_->setCurrentWidget(receivePage_); };
    tabs_->addTab(contactsPage_, "Contacts");
    tabs_->addTab(historyPage(), "History");
    earnings_ = new WalletEarningsPage(unit_);
    earnings_->onSummary = [this](const QString& text) { earned_->setText(text); earned_->setVisible(!text.isEmpty()); };
    letEarningsOpen();
    tabs_->addTab(earnings_, "Earnings");
    box->addWidget(tabs_, 1);

    connect(tabs_, &QTabWidget::currentChanged, this, [this](int) { refreshWallet(); if (tabs_->currentWidget() == historyPage_) lookedAtHistory(); });
    connect(refresh_, &QPushButton::clicked, this, [this] { asked_ = true; historyRead_.clear(); refreshWallet(); });
    new LoadingOutline(refresh_, [this] {
        if (!pending_) asked_ = false;
        const bool first = !property("pgn_wallet_account_observed").toBool();
        return first && !ready_() ? (nodeTrouble().isEmpty() ? QString("Waiting for the node\u2026") : QString{})
            : pending_ && (first || asked_) ? QString("Reading the wallet\u2026") : QString{};
    });
    connect(unlock_, &QPushButton::clicked, this, [this] { openWithPassphrase(); });
    connect(lock_, &QPushButton::clicked, this, [this] {
        const QPointer<WalletAccountPanel> weak(this);
        request_("walletlock", {}, [weak, provider = providerGeneration_](QJsonValue, QString error) {
            if (!weak || weak->providerGeneration_ != provider) return;
            if (!error.isEmpty()) showHint(weak->account_, saidPlainly(error));
            weak->refreshWallet();
        });
    });
    connect(backup_, &QPushButton::clicked, this, [this] { if (onBackup) onBackup(walletName_); });
    connect(passphrase_, &QPushButton::clicked, this, [this] {
        const QPointer<WalletAccountPanel> weak(this);
        (new WalletPassphraseDialog(request_, walletTitle(), encrypted_, [weak] { if (weak) weak->refreshWallet(); },
                                    [weak, wallet = walletName_] { if (weak && weak->onBackup) weak->onBackup(wallet); }, this))->open();
    });
    hideAmounts(QSettings().value("wallet/hide_amounts", false).toBool());
    showAddress({}, {}, {});
    // A contact added, renamed or deleted shows at once in every page.
    book_.watch(this, [this] { if (historyShown_) { presentHistory(); presentFlow(); } });
    updateProviderControls();
    sendPage_->setWallet({request_, walletKey(), walletTitle(), light_, false, false});
    clock_.setInterval(5000);
    connect(&clock_, &QTimer::timeout, this, [this] { if (isVisible() || (watched && watched())) refreshWallet(); });
    clock_.start();
}

int WalletAccountPanel::pageCount() const { return tabs_->count(); }
void WalletAccountPanel::showHint(QLabel* label, const QString& text)
{
    label->setTextFormat(Qt::PlainText); // the words of a node may be in it
    if (label->text() != text) label->setText(text);
    label->setVisible(!text.isEmpty());
}
QString WalletAccountPanel::walletKey() const { return light_ ? QStringLiteral("mining") : QStringLiteral("core:") + walletName_; }
QString WalletAccountPanel::walletTitle() const
{
    if (light_) return QStringLiteral("Mining wallet");
    return walletName_.isEmpty() ? QStringLiteral("PGN Core wallet") : QStringLiteral("PGN Core wallet · ") + walletName_;
}

// ---- Balances ----------------------------------------------------------------------------------------------------
QWidget* WalletAccountPanel::balancesPage(NetworkMetricsHub* metrics)
{
    auto* page = new QWidget(tabPages(tabs_));
    auto* box = new QVBoxLayout(page);
    box->setContentsMargins(0, 8, 0, 4);
    box->setSpacing(8);
    auto* top = new QHBoxLayout;
    top->setSpacing(12);
    // The available balance is the one large thing on the page, and Send the one filled button.
    auto* sums = walletCard();
    auto* sumsBox = new QVBoxLayout(sums);
    sumsBox->setContentsMargins(16, 8, 16, 10);
    sumsBox->setSpacing(2);
    auto* caption = new QLabel("Available");
    caption->setStyleSheet(WalletCaptionStyle());
    auto* goSend = new QPushButton("Send");
    goSend->setObjectName("pgn-wallet-go-send");
    goSend->setProperty("pgn_primary", true);
    auto* goReceive = new QPushButton("Receive");
    goReceive->setObjectName("pgn-wallet-go-receive");
    // Beside the caption: in the row of the other sums they made the page wider than a small window.
    auto* first = new QHBoxLayout;
    first->setSpacing(8);
    first->addWidget(caption);
    hide_ = new QPushButton;
    hide_->setObjectName("pgn-wallet-hide-amounts");
    hide_->setProperty("walletRole", "link");
    hide_->setCursor(Qt::PointingHandCursor);
    hide_->setToolTip("Cover every sum of the wallet, for example while someone looks at your screen. What you type and review in Send stays readable.");
    connect(hide_, &QPushButton::clicked, this, [this] { hideAmounts(!walletAmountsHidden()); });
    first->addWidget(hide_);
    first->addStretch(1);
    first->addWidget(goSend);
    first->addWidget(goReceive);
    sumsBox->addLayout(first);
    balances_[0] = new QLabel("— " + unit_);
    balances_[0]->setObjectName("pgn-wallet-balance-available");
    balances_[0]->setStyleSheet(WalletBalanceStyle());
    balances_[0]->setTextInteractionFlags(Qt::TextSelectableByMouse);
    sumsBox->addWidget(balances_[0]);
    balanceHint_ = new QLabel("Waiting for the node. Your balance appears here as soon as it answers.");
    balanceHint_->setObjectName("pgn-wallet-balance-hint");
    balanceHint_->setStyleSheet(WalletHintStyle());
    balanceHint_->setWordWrap(true);
    sumsBox->addWidget(balanceHint_);
    // Where the cause of a change is written, under the figures: always there, so that nothing moves when it comes.
    sumsBox->addItem(new QSpacerItem(0, WalletBalanceCause::Line + 4, QSizePolicy::Minimum, QSizePolicy::Expanding));
    auto* row = new QHBoxLayout;
    row->setSpacing(8);
    for (int i = 1; i < 3; ++i) {
        auto* name = new QLabel(i == 1 ? "Pending" : "Immature");
        name->setStyleSheet(WalletCaptionStyle());
        name->setToolTip(i == 1 ? "Received, but not yet confirmed by a block."
                                : immatureTip());
        balances_[i] = new QLabel("— " + unit_);
        balances_[i]->setObjectName(i == 1 ? "pgn-wallet-balance-pending" : "pgn-wallet-balance-immature");
        balances_[i]->setStyleSheet(WalletFigureStyle());
        balances_[i]->setTextInteractionFlags(Qt::TextSelectableByMouse);
        (i == 1 ? pendingCaption_ : immatureCaption_) = name;
        balances_[i]->setContentsMargins(0, 0, 12, 0);
        row->addWidget(name);
        row->addWidget(balances_[i]);
    }
    // The Mining wallet reads blocks only: a payment on its way must not look lost.
    confirmedOnly_ = walletLabel("Payments appear once a block confirms them.", "quiet");
    confirmedOnly_->setObjectName("pgn-wallet-confirmed-only");
    row->addWidget(confirmedOnly_, 1);
    row->addStretch();
    sumsBox->addLayout(row);
    for (int i = 0; i < 3; ++i) rolls_[i] = new WalletRoll(balances_[i]);
    cause_ = new WalletBalanceCause(balances_[0]);
    cause_->floor = [this] { return balanceHint_->isVisible() ? balanceHint_->y() : pendingCaption_->y(); };
    cause_->nameOf = [this](const QJsonObject& entry) {
        const auto* contact = book_.find(withPayee(entry).value("address").toString());
        return contact ? contact->name : QString{};
    };
    top->addWidget(sums, 13);

    // The three latest entries, as on Bitcoin Core's overview; the whole list is one click away.
    latest_ = walletCard();
    latest_->setObjectName("pgn-wallet-latest");
    auto* latestBox = new QVBoxLayout(latest_);
    latestBox->setContentsMargins(16, 10, 16, 10);
    latestBox->setSpacing(6);
    auto* head = new QHBoxLayout;
    head->addWidget(walletLabel("Latest activity", "title"), 1);
    auto* all = new QPushButton("See all");
    all->setProperty("walletRole", "link");
    all->setCursor(Qt::PointingHandCursor);
    head->addWidget(all);
    latestBox->addLayout(head);
    auto* grid = new QGridLayout;
    grid->setHorizontalSpacing(12);
    grid->setVerticalSpacing(9);
    grid->setColumnStretch(1, 1);
    for (int i = 0; i < 3; ++i) {
        LatestRow entry;
        entry.type = new QLabel;
        entry.type->setProperty("walletRole", "value");
        entry.when = new QLabel;
        entry.when->setProperty("walletRole", "quiet");
        entry.amount = new QLabel;
        grid->addWidget(entry.type, i, 0);
        grid->addWidget(entry.when, i, 1);
        grid->addWidget(entry.amount, i, 2, Qt::AlignRight);
        for (auto* label : {entry.type, entry.when, entry.amount}) label->hide();
        latestRows_.push_back(entry);
    }
    for (auto& line : latestRows_) for (auto* label : {line.type, line.when, line.amount}) line.rolls.append(new WalletRoll(label));
    latestBox->addLayout(grid);
    latestEmpty_ = walletLabel(Reading);
    latestBox->addWidget(latestEmpty_);
    earned_ = new QPushButton;
    earned_->setObjectName("pgn-wallet-earned-summary");
    earned_->setProperty("walletRole", "link");
    earned_->setCursor(Qt::PointingHandCursor);
    earned_->setToolTip("What mining brought, day by day, and what for.");
    earned_->hide();
    connect(earned_, &QPushButton::clicked, this, [this] { tabs_->setCurrentWidget(earnings_); });
    latestBox->addWidget(earned_, 0, Qt::AlignLeft);
    latestBox->addStretch();
    top->addWidget(latest_, 9);
    box->addLayout(top);
    news_ = new WalletNotice;
    news_->setObjectName("pgn-wallet-news");
    news_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
    news_->hide();
    box->addWidget(news_);
    flow_ = new WalletFlowView(unit_);
    flow_->onSee = [this](const QString& txid) { showTransaction(txid); };
    box->addWidget(flow_);
    box->addWidget(createNetworkMetricsView(metrics), 1);

    connect(goSend, &QPushButton::clicked, this, [this] { tabs_->setCurrentWidget(sendPage_); sendPage_->focusFirst(); });
    connect(goReceive, &QPushButton::clicked, this, [this] { showReceivingSetup(); });
    connect(all, &QPushButton::clicked, this, [this] { tabs_->setCurrentWidget(historyPage_); });
    return page;
}

// ---- Send --------------------------------------------------------------------------------------------------------
void WalletAccountPanel::createSendPage()
{
    sendPage_ = new WalletSendPage(book_, journal_, unit_, testnet_);
    sendPage_->onLeft = [this] { historyRead_.clear(); contactsPage_->present(); refreshWallet(); };
    sendPage_->onSee = [this](const QString& txid) { showTransaction(txid); };
    sendPage_->onContacts = [this] { tabs_->setCurrentWidget(contactsPage_); if (book_.contacts().isEmpty()) contactsPage_->create(); };
}
void WalletAccountPanel::payTo(const QString& address, std::optional<qint64> amount)
{
    tabs_->setCurrentWidget(sendPage_);
    sendPage_->payTo(address, amount);
}
// The wallet's history tells whether a payment without an answer left.
bool WalletAccountPanel::matchLostPayments()
{
    const bool found = journal_.reconcile(walletKey(), paymentsSeen());
    if (found) sendPage_->lostFound();
    presentUnanswered();
    return found;
}
// Those that may be a payment without an answer; or all of them: that one never left is proved by an older one.
QList<wallet::PaymentJournal::Seen> WalletAccountPanel::paymentsSeen(bool all) const
{
    QList<wallet::PaymentJournal::Seen> seen;
    const auto waiting = journal_.unanswered(walletKey());
    if (waiting.isEmpty()) return seen;
    const auto oldest = all ? 0 : std::ranges::min(waiting, {}, &wallet::JournalPayment::at).at.toSecsSinceEpoch() - wallet::PaymentJournal::ClockGap;
    if (!read_) return seen;
    if (all) return read_->payments;
    for (const auto& one : read_->payments) if (one.time >= oldest) seen.append(one);
    return seen;
}
// The oldest payment without an answer, above the history that could hold it. It goes away when it is found, or when the
// user says that it never left and the wallet confirms it: a warning that nothing can end is no longer read.
void WalletAccountPanel::presentUnanswered()
{
    const auto waiting = journal_.unanswered(walletKey());
    const auto oldest = waiting.isEmpty() ? 0 : waiting.last().id;
    const bool undecided = journal_.undecided(oldest);
    const auto shown = 2 * oldest + undecided;
    if (shown == unansweredShown_) return;
    unansweredShown_ = shown;
    if (!oldest) return unanswered_->hide();
    const auto payment = waiting.last();
    const auto& to = payment.outputs.first().address;
    const auto name = book_.nameOf(to);
    const auto count = waiting.size();
    unanswered_->say([this, payment, count, undecided, to = (name.isEmpty() ? to : name) + (payment.outputs.size() > 1 ? QString(" and %1 more").arg(payment.outputs.size() - 1) : QString{})] { return QString("%1Your payment of %2 %3 to %4, %5, had no answer: it may have left. %6")
        .arg(count > 1 ? QString("1 of %1 \u00b7 ").arg(count) : QString{}, shownMoney(wallet::formatAtomicPgn(payment.total(), true)), unit_, to,
             walletWhen(payment.at.toSecsSinceEpoch()).toLower(),
             undecided ? QString("Another one of the same amount had none either, and the list holds fewer of them: nothing tells which one left.") : QString("Horizon looks for it here.")); }, "This payment never left", [this, payment] { askUnanswered(payment); }, true);
}
void WalletAccountPanel::askUnanswered(const wallet::JournalPayment& payment)
{
    unanswered_->say("Asking the wallet\u2026");
    sendPage_->askFate(payment, paymentsSeen(true), [this, payment](wallet::Fate fate, QString why) {
        if (fate == wallet::Fate::Unknown) return unanswered_->say(why, "Look again", [this, payment] { askUnanswered(payment); }, true);
        if (fate == wallet::Fate::Unprovable) return unanswered_->say(why, "Stop watching it", [this, payment] {
            journal_.drop(payment.id);
            unansweredShown_ = 0;
            unanswered_->hide();
            presentUnanswered();
        }, true);
        if (journal_.unanswered(walletKey()).isEmpty()) unansweredShown_ = 0; // the last word stays until it is closed
        if (fate == wallet::Fate::Left) {
            unanswered_->say("This payment did leave. It is in the list.");
            historyRead_.clear();
            return refreshWallet();
        }
        unanswered_->say("The wallet confirms it: this payment never left, and no coin was taken.", "Fill the form again", [this, payment] {
            unanswered_->hide();
            tabs_->setCurrentWidget(sendPage_);
            sendPage_->payAgain(payment);
        });
    });
}
// A bar of Earnings opens the History on its days. The Mining wallet's own history has no rewards to show.
void WalletAccountPanel::letEarningsOpen()
{
    if (light_) earnings_->setSee({});
    else earnings_->setSee([this](QDate from, QDate to) {
        search_->clear();
        kinds_->button(int(WalletEntryKind::Reward))->setChecked(true);
        from_->setDate(from);
        to_->setDate(to);
        period_->setCurrentIndex(int(HistoryPeriod::Chosen));
        presentHistoryFilter();
        tabs_->setCurrentWidget(historyPage_);
    });
}
// The coins on their way, from the entries just read: nothing in the picture is made up.
void WalletAccountPanel::presentFlow()
{
    WalletFlowModel::Reading reading;
    if (read_) for (const auto& entry : read_->flow) reading.entries.append(withPayee(entry));
    reading.seen = seen_;
    reading.nameOf = [this](const QString& address) {
        const auto* contact = book_.find(address);
        return contact ? std::pair(contact->name, contact->color) : std::pair(QString{}, 7);
    };
    flow_->read(reading);
    reading.blockSeconds = flow_->model().blockSeconds();
    sendPage_->follow(std::move(reading));
}
// Has another node asked for a payment that waits for its block? Core knows ("unbroadcast"), and tells it only when asked.
void WalletAccountPanel::askSeen()
{
    if (light_ || !read_) return; // the Mining wallet shows a payment once it is in a block
    int asked = 0;
    const auto waiting = read_->waiting; // an answer may come at once, and a newer reading with it
    for (const auto& txid : waiting) {
        if (asking_.contains(txid)) continue;
        if (++asked > WalletFlowModel::MostPayments) return;
        // Missing twice, and the history read since still shows it out of any block.
        if (missing_.value(txid) == 2) {
            ++missing_[txid]; // told once
            seen_.remove(txid);
            presentFlow();
            news_->say([this, words = paymentWords(txid)] { return "Your payment" + words() + " left this node's waiting list. PGN Core offers it again by itself: don't send it again."; },
                       "See it", [this, txid] { news_->hide(); showTransaction(txid); });
        }
        asking_.insert(txid);
        const QPointer<WalletAccountPanel> weak(this);
        const auto provider = providerGeneration_;
        request_("getmempoolentry", {txid}, [weak, provider, txid](QJsonValue value, QString error) {
            if (!weak || weak->providerGeneration_ != provider) return;
            weak->asking_.remove(txid);
            if (wallet::coreErrorCode(error) == -5) { // or it has just entered a block: the next reading tells
                if (weak->held_.contains(txid)) ++weak->missing_[txid];
                return;
            }
            if (error.isEmpty()) { weak->held_.insert(txid); weak->missing_.remove(txid); }
            const auto left = value.toObject().value("unbroadcast");
            if (!error.isEmpty() || !left.isBool() || left.toBool() || weak->seen_.value(txid)) return;
            weak->seen_.insert(txid, true);
            weak->presentFlow();
        });
    }
}
// " of 5 tPGN to Robert", as much as the list of payments knows; asked again when the sums are covered or shown.
std::function<QString()> WalletAccountPanel::paymentWords(const QString& txid) const
{
    const auto payment = journal_.payment(txid);
    if (!payment || payment->outputs.isEmpty()) return [] { return QString{}; };
    const auto to = payment->outputs.first().address, name = book_.nameOf(to);
    const auto whom = (payment->guessed ? " probably to " : " to ") + (payment->outputs.size() > 1 ? QString("%1 recipients").arg(payment->outputs.size()) : name.isEmpty() ? to : name);
    return [sum = wallet::formatAtomicPgn(payment->total(), true), rest = " " + unit_ + whom] { return " of " + shownMoney(sum) + rest; };
}
// What happened while nobody was looking: coins received, a payment that has just entered its block. Mining rewards are
// not told one by one: they come all day long, and the picture above shows them.
static QString lookedKey(const QString& wallet) { return "wallet/looked/" + QString::fromLatin1(wallet.toUtf8().toHex()); }
void WalletAccountPanel::presentNews()
{
    if (!list_ || !read_) return;
    QHash<QString, bool> leaving;
    QStringList arrived, fallen; // in a block since the last reading; replaced by another that used the same coins
    qint64 sum = 0;
    int received = 0;
    QString last, on;
    const auto looked = QSettings().value(lookedKey(walletKey())).toLongLong();
    const qint64 newest = list_->rows.empty() ? 0 : list_->rows.front().when;
    for (auto it = leaving_.cbegin(); it != leaving_.cend(); ++it) {
        const auto confirmations = read_->sent.value(it.key());
        if (it.value() && confirmations) (confirmations < 0 ? fallen : arrived).append(it.key());
    }
    for (const auto& txid : read_->waiting) leaving.insert(txid, true);
    for (const auto& row : list_->rows) {
        if (!looked || row.when <= looked) break; // the newest come first
        if (row.kind != WalletEntryKind::Received || row.internal || row.entry.value("confirmations").toInteger() < 0) continue;
        if (!received++) { last = row.entry.value("txid").toString(); on = row.entry.value("label").toString(); }
        sum += wallet::exactAtomicField(row.entry, "amount").value_or(0);
    }
    leaving_ = std::move(leaving);
    if (!looked) QSettings().setValue(lookedKey(walletKey()), std::max<qint64>(newest, 1)); // the first time: all of it is old
    const auto money = [this](qint64 amount) { return shownMoney(wallet::formatAtomicPgn(amount, true)) + " " + unit_; };
    if (!fallen.isEmpty()) {
        news_->say([words = paymentWords(fallen.first())] { return "Your payment" + words() + " will not arrive: another payment used the same coins first."; }, "See it", [this, txid = fallen.first()] { news_->hide(); showTransaction(txid); });
    } else if (!arrived.isEmpty()) {
        news_->say([words = paymentWords(arrived.first())] { return "Your payment" + words() + " is in a block."; },
                   "See it", [this, txid = arrived.first()] { news_->hide(); showTransaction(txid); });
    } else if (received && tabs_->currentWidget() != historyPage_)
        news_->say([money, sum, received, on] { return received == 1 ? money(sum) + " received" + (on.isEmpty() ? QString{} : " on " + on) + "." : QString("%1 payments received since you last looked, %2 in all.").arg(received).arg(money(sum)); },
                   "See it", [this, last] { showTransaction(last); });
    if (tabs_->currentWidget() == historyPage_ && isVisible()) return lookedAtHistory();
    tabs_->setTabText(tabs_->indexOf(historyPage_), received ? QString("History (%1)").arg(received) : QString("History"));
}
void WalletAccountPanel::lookedAtHistory()
{
    if (!list_) return;
    const auto newest = list_->rows.empty() ? qint64(1) : std::max<qint64>(1, list_->rows.front().when);
    QSettings settings;
    if (settings.value(lookedKey(walletKey())).toLongLong() < newest) settings.setValue(lookedKey(walletKey()), newest);
    tabs_->setTabText(tabs_->indexOf(historyPage_), "History");
    news_->hide();
}
void WalletAccountPanel::showTransaction(const QString& txid)
{
    search_->clear();
    period_->setCurrentIndex(0);
    kinds_->button(0)->click();
    tabs_->setCurrentWidget(historyPage_);
    seek_ = txid; // its page is looked for in the whole list
    presentHistoryFilter();
}
QStringList WalletAccountPanel::unnamedPayees() const
{
    QStringList found;
    QSet<QString> scripts; // one line for each person, whichever way the address is spelled
    const auto offer = [&](const QString& address) {
        const auto script = wallet::checkAddress(address, testnet_).script;
        if (script.isEmpty() || scripts.contains(script) || book_.find(address)) return;
        scripts.insert(script);
        found.append(address);
    };
    for (const auto& payment : journal_.payments(walletKey(), 50)) for (const auto& output : payment.outputs) offer(output.address);
    // Payments made before Horizon kept them, or from the console: PGN Core still knows whom they were for.
    if (read_) for (const auto& address : read_->payees) offer(address);
    return found;
}
void WalletAccountPanel::openWithPassphrase()
{
    bool okay = false;
    const auto provider = providerGeneration_;
    const QPointer<WalletAccountPanel> weak(this);
    auto secret = QInputDialog::getText(this, "Unlock " + walletTitle(), "Wallet passphrase (the wallet locks again after 60 seconds)",
                                        QLineEdit::Password, {}, &okay);
    if (!weak || !okay || secret.isEmpty() || providerGeneration_ != provider) return;
    request_("walletpassphrase", {secret, 60}, [weak, provider](QJsonValue, QString error) {
        if (!weak || weak->providerGeneration_ != provider) return;
        showHint(weak->account_, saidPlainly(error));
        if (error.isEmpty()) weak->locked_ = false;
        weak->refreshWallet();
    });
    secret.fill(QChar(0));
}
// ---- Receive -----------------------------------------------------------------------------------------------------
QWidget* WalletAccountPanel::receivePage()
{
    auto* page = receivePage_ = new QWidget(tabPages(tabs_));
    auto* row = new QHBoxLayout(page);
    row->setContentsMargins(0, 12, 0, 4);
    row->setSpacing(12);
    auto* left = new QWidget;
    left->setProperty("walletPlain", true);
    left->setMaximumWidth(460);
    left->setMinimumWidth(380);
    auto* column = new QVBoxLayout(left);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(12);
    auto* shown = walletCard();
    auto* box = new QVBoxLayout(shown);
    box->setContentsMargins(18, 16, 18, 16);
    box->setSpacing(8);
    box->addWidget(walletLabel("Your receiving address", "title"));
    address_ = new WalletCodeLabel;
    address_->setObjectName("pgn-wallet-receiving-address");
    address_->setAccessibleName("Receiving address");
    address_->setStyleSheet(walletMonoStyle(17));
    address_->setMinimumHeight(52);
    box->addWidget(address_);
    addressState_ = walletLabel({}, "quiet");
    addressState_->setObjectName("pgn-wallet-receiving-state");
    addressState_->setTextFormat(Qt::PlainText);
    box->addWidget(addressState_);
    auto* actions = new QHBoxLayout;
    copyAddress_ = new QPushButton("Copy address");
    copyAddress_->setObjectName("pgn-wallet-copy-address");
    copyAddress_->setProperty("pgn_primary", true);
    actions->addWidget(copyAddress_);
    proveAddress_ = new QPushButton("Sign a message\u2026");
    proveAddress_->setObjectName("pgn-wallet-sign-message");
    proveAddress_->setProperty("walletRole", "link");
    proveAddress_->setCursor(Qt::PointingHandCursor);
    proveAddress_->setToolTip("Prove that this address is yours, or check the proof of someone else.");
    connect(proveAddress_, &QPushButton::clicked, this, [this] {
        auto* dialog = new WalletMessageDialog(request_, shownAddress_, testnet_, this);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->open();
    });
    actions->addWidget(proveAddress_);
    actions->addStretch();
    box->addLayout(actions);
    // The same address with an amount and a reason: whoever pays has nothing to type.
    box->addSpacing(6);
    box->addWidget(walletLabel("Ask for a payment", "title"));
    auto* asks = new QHBoxLayout;
    asks->setSpacing(8);
    askAmount_ = new QLineEdit;
    askAmount_->setObjectName("pgn-wallet-ask-amount");
    askAmount_->setPlaceholderText("Any amount");
    askAmount_->setAccessibleName("Amount asked, in " + unit_);
    askAmount_->setMaxLength(64);
    askNote_ = new QLineEdit;
    askNote_->setObjectName("pgn-wallet-ask-note");
    askNote_->setPlaceholderText("What it is for (they see it)");
    askNote_->setAccessibleName("What the payment is for");
    askNote_->setMaxLength(wallet::PaymentJournal::NoteLength);
    asks->addWidget(askAmount_, 2);
    asks->addWidget(askNote_, 3);
    box->addLayout(asks);
    auto* asking = new QHBoxLayout;
    copyLink_ = new QPushButton("Copy payment link");
    copyLink_->setObjectName("pgn-wallet-copy-link");
    copyLink_->setToolTip("A link to send in a message. Pasted in the Send page of Horizon, it fills the address, the amount and the note.");
    asking->addWidget(copyLink_);
    requestState_ = walletLabel({}, "quiet");
    requestState_->setObjectName("pgn-wallet-ask-state");
    requestState_->setTextFormat(Qt::PlainText);
    asking->addWidget(requestState_, 1);
    box->addLayout(asking);
    column->addWidget(shown);
    newAddress_ = walletCard();
    auto* make = new QVBoxLayout(newAddress_);
    make->setContentsMargins(18, 14, 18, 14);
    make->setSpacing(8);
    make->addWidget(walletLabel("New address", "title"));
    auto* fields = new QHBoxLayout;
    fields->setSpacing(8);
    label_ = new QLineEdit;
    label_->setObjectName("pgn-wallet-address-label");
    label_->setPlaceholderText("Label, for example who pays you (optional)");
    label_->setAccessibleName("Label of the new address");
    generate_ = new QPushButton("Create");
    generate_->setObjectName("pgn-wallet-create-address");
    fields->addWidget(label_, 1);
    fields->addWidget(generate_);
    make->addLayout(fields);
    auto* why = walletLabel("One address for each payer keeps your payments apart. Older addresses keep working.", "quiet");
    make->addWidget(why);
    column->addWidget(newAddress_);
    column->addStretch();
    row->addWidget(left, 9);
    auto* list = new QWidget;
    list->setProperty("walletPlain", true);
    auto* listBox = new QVBoxLayout(list);
    listBox->setContentsMargins(0, 0, 0, 0);
    listBox->setSpacing(6);
    lists_ = new QButtonGroup(this);
    auto* chips = new QHBoxLayout;
    chips->setSpacing(6);
    for (int i = 0; i < 2; ++i) {
        auto* chip = new ChartChip(i ? "Requests" : "Addresses");
        chip->setObjectName(i ? "pgn-wallet-list-requests" : "pgn-wallet-list-addresses");
        chip->setChecked(i == 0);
        lists_->addButton(chip, i);
        chips->addWidget(chip);
    }
    chips->addStretch();
    listBox->addLayout(chips);
    addressesEmpty_ = emptyState("pgn-wallet-addresses-empty");
    listBox->addWidget(addressesEmpty_);
    addresses_ = walletTable({"Label", "Address", "State", "Received · " + unit_}, {3});
    addresses_->setObjectName("pgn-wallet-addresses");
    addresses_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    listBox->addWidget(addresses_, 1);
    requests_ = walletTable({"Asked", "What it is for", "Amount · " + unit_, "State"}, {2});
    requests_->setObjectName("pgn-wallet-requests");
    requests_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    requestAmounts_ = new WalletRequestDelegate({2}, requests_);
    requests_->setItemDelegate(requestAmounts_);
    requests_->hide();
    listBox->addWidget(requests_, 1);
    requestTools_ = new QWidget;
    requestTools_->setProperty("walletPlain", true);
    auto* tools = new QHBoxLayout(requestTools_);
    tools->setContentsMargins(0, 0, 0, 0);
    auto* again = new QPushButton("Copy its link");
    again->setObjectName("pgn-wallet-request-link");
    auto* forget = new QPushButton("Remove from the list");
    forget->setObjectName("pgn-wallet-request-forget");
    forget->setToolTip("The address keeps working: coins sent to it still arrive.");
    tools->addWidget(again);
    tools->addWidget(forget);
    tools->addStretch();
    requestTools_->hide();
    listBox->addWidget(requestTools_);
    row->addWidget(list, 13);

    connect(lists_, &QButtonGroup::idClicked, this, [this](int) { presentRequests(); });
    connect(copyLink_, &QPushButton::clicked, this, [this] { askPayment(); });
    for (auto* line : {askAmount_, askNote_}) {
        connect(line, &QLineEdit::returnPressed, copyLink_, &QPushButton::click);
        connect(line, &QLineEdit::textEdited, this, [this] { requestState_->clear(); });
    }
    bindWalletCopy(again, [this] { const auto one = chosenRequest(); return one ? wallet::paymentLinkText({one->address, one->amount, one->note}) : QString{}; });
    connect(forget, &QPushButton::clicked, this, [this] { if (const auto one = chosenRequest()) { journal_.forgetRequest(one->id); presentRequests(); } });

    bindWalletCopy(copyAddress_, [this] { return shownAddress_; });
    connect(addresses_, &QTableWidget::currentCellChanged, this, [this](int at) {
        if (at < 0 || !addresses_->item(at, 1) || !addresses_->item(at, 2)) return;
        showAddress(addresses_->item(at, 1)->text(), addresses_->item(at, 0)->data(Qt::UserRole).toString(), addresses_->item(at, 2)->text());
    });
    connect(generate_, &QPushButton::clicked, this, [this] {
        const auto label = label_->text().trimmed();
        if (internalLabel(label)) { // Horizon finds its own addresses by these names
            setWalletRole(addressState_, "attention");
            addressState_->setText("Horizon uses this name for itself. Choose another label.");
            label_->setFocus();
            return;
        }
        generate_->setEnabled(false);
        const auto provider = providerGeneration_;
        const QPointer<WalletAccountPanel> weak(this);
        request_("getnewaddress", {label, "bech32"}, [weak, provider, label](QJsonValue value, QString error) {
            if (!weak || weak->providerGeneration_ != provider) return;
            weak->generate_->setEnabled(true);
            if (error.isEmpty() && (!value.isString() || value.toString().isEmpty())) error = "The wallet did not return an address.";
            if (!error.isEmpty()) {
                setWalletRole(weak->addressState_, "attention");
                weak->addressState_->setText(error.contains("Core RPC read failed") ? QString("PGN Core did not answer. Look at the list below before you try again.") : "No address was created. " + error.left(400));
                return;
            }
            weak->label_->clear();
            weak->showAddress(value.toString(), label, "Not used yet");
            auto* card = weak->address_->parentWidget();
            if (!weak->made_) weak->made_ = new WalletOutline(card);
            if (card->layout()) card->layout()->activate(); // the place of the new words, before the outline goes round them
            weak->made_->close(weak->address_->geometry().adjusted(-9, -5, 9, 5));
            weak->refreshWallet();
        });
    });
    connect(label_, &QLineEdit::returnPressed, generate_, &QPushButton::click);
    return page;
}
void WalletAccountPanel::askPayment()
{
    const auto text = askAmount_->text().trimmed();
    const auto amount = text.isEmpty() ? std::nullopt : wallet::parsePgnTransfer(text);
    const auto say = [this](const QString& words, const char* role) { requestWords_ = {}; setWalletRole(requestState_, role); requestState_->setText(words); };
    if (shownAddress_.isEmpty()) return say("Create an address first.", "attention");
    // What has already arrived must be known first, or it would pay this request.
    if (!historyShown_) return say("Horizon is still reading what this wallet has received. Ask again in a moment.", "attention");
    if (!text.isEmpty() && (!amount || *amount <= 0)) { askAmount_->setFocus(); return say("This amount is not right. Write it like 12.5.", "attention"); }
    const auto note = wallet::cleanContactText(askNote_->text(), wallet::PaymentJournal::NoteLength);
    QGuiApplication::clipboard()->setText(wallet::paymentLinkText({shownAddress_, amount, note}));
    QStringList known; // what is already on this address: the same sum received before does not pay it
    const auto script = wallet::checkAddress(shownAddress_, testnet_).script;
    for (const auto& one : receipts(QDateTime::currentSecsSinceEpoch() - wallet::PaymentJournal::ClockGap)) if (wallet::checkAddress(one.address, testnet_).script == script) known.append(one.id);
    const auto kept = journal_.keepRequest({0, shownAddress_, amount, note, QDateTime::currentDateTime(), known});
    say(kept ? "Link copied. Horizon says here when it is paid." : "Link copied, but it could not be kept in the list.", kept ? "good" : "attention");
    askAmount_->clear();
    askNote_->clear();
    lists_->button(1)->setChecked(true);
    presentRequests();
}
// Those of this moment and after it.
QList<wallet::Receipt> WalletAccountPanel::receipts(qint64 since) const
{
    QList<wallet::Receipt> all;
    if (read_) for (const auto& one : read_->receipts) if (one.time >= since) all.append(one);
    return all;
}
std::optional<wallet::PaymentRequest> WalletAccountPanel::chosenRequest() const
{
    const auto* item = requests_->currentRow() < 0 ? nullptr : requests_->item(requests_->currentRow(), 0);
    if (item) for (const auto& one : journal_.requests()) if (one.id == item->data(Qt::UserRole).toLongLong()) return one;
    return {};
}
// Whether the coins asked have come, from the entries just read.
void WalletAccountPanel::presentRequests()
{
    // Only those of the wallet on screen: its addresses are in the other list.
    QSet<QString> own;
    for (int i = 0; i < addresses_->rowCount(); ++i) if (const auto* item = addresses_->item(i, 1)) own.insert(wallet::checkAddress(item->text(), testnet_).script);
    own.insert(wallet::checkAddress(shownAddress_, testnet_).script);
    auto all = journal_.requests();
    all.removeIf([&](const wallet::PaymentRequest& one) { return !own.contains(wallet::checkAddress(one.address, testnet_).script); });
    qint64 oldest = std::numeric_limits<qint64>::max();
    for (const auto& one : all) oldest = std::min(oldest, one.at.toSecsSinceEpoch() - wallet::PaymentJournal::ClockGap);
    const auto states = wallet::requestStates(all, all.isEmpty() ? QList<wallet::Receipt>{} : receipts(oldest));
    const bool shown = lists_->checkedId() == 1;
    int waiting = 0;
    for (const auto& state : states) waiting += !state.paid;
    lists_->button(1)->setText(waiting ? QString("Requests \u00b7 %1 waiting").arg(waiting) : QString("Requests"));
    addresses_->setVisible(!shown);
    requests_->setVisible(shown);
    requestTools_->setVisible(shown && !all.isEmpty());
    if (shown) showHint(addressesEmpty_, all.isEmpty() ? QString("No request yet. Give an amount and a reason on the left, and send the link.") : QString{});
    else if (addresses_->rowCount()) showHint(addressesEmpty_, {});
    const auto chosen = chosenRequest();
    const QSignalBlocker quiet(requests_);
    requests_->setRowCount(int(all.size()));
    for (int i = 0; i < all.size(); ++i) {
        const auto& one = all[i];
        const auto& state = states[i];
        const auto words = state.settled ? (state.probable ? "Probably received " : "\u2713 Received ") + walletWhen(state.last) : state.paid ? QString("Arrived, not in a block yet")
            : state.received ? shownMoney(wallet::formatAtomicPgn(state.received, true)) + " arrived so far" : QString("Waiting");
        const QStringList cells{walletWhen(one.at.toSecsSinceEpoch()), one.note.isEmpty() ? QString("\u2014") : one.note, one.amount ? wallet::formatAtomicPgn(*one.amount, true) : QString("Any"), words};
        for (int column = 0; column < cells.size(); ++column) {
            auto* item = requests_->item(i, column);
            if (!item) requests_->setItem(i, column, item = new QTableWidgetItem);
            if (item->text() != cells[column]) item->setText(cells[column]);
            item->setToolTip(plainTip(column == 1 ? cells[1] : one.address));
            if (column == 0) item->setData(Qt::UserRole, qlonglong(one.id));
            if (column == 2) {
                item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
                item->setData(WalletRequestDelegate::PartRole, state.paid ? 1. : one.amount && *one.amount > 0 ? std::clamp(double(state.received) / double(*one.amount), 0., 1.) : 0.);
                item->setData(WalletRequestDelegate::BlockRole, state.settled && !state.probable);
            }
            if (column == 3) item->setForeground(state.settled && !state.probable ? QColor("#69efc5") : state.received ? QColor("#ffad4a") : QColor("#9fc4c4"));
        }
        if (chosen && chosen->id == one.id) requests_->selectRow(i);
        // Said once, at the moment it happens, and not for what was already paid when the wallet opened.
        if (const auto before = paidBefore_.constFind(one.id); before != paidBefore_.cend() && *before < state.paid + state.settled) {
            requestWords_ = [this, sum = wallet::formatAtomicPgn(state.received, true), reason = one.note.isEmpty() ? QString{} : " for " + one.note, settled = state.settled, probable = state.probable] {
                if (settled && probable) return shownMoney(sum) + " " + unit_ + " probably received" + reason + ": this wallet doesn't tell when they were sent. Look at the entry in History.";
                return settled ? "\u2713 " + shownMoney(sum) + " " + unit_ + " received" + reason + "." : shownMoney(sum) + " " + unit_ + " arrived" + reason + ", not in a block yet: wait before you count on it.";
            };
            setWalletRole(requestState_, state.settled && !state.probable ? "good" : "attention");
            requestState_->setText(requestWords_());
        } else if (before != paidBefore_.cend() && *before > state.paid + state.settled) { // the good news is no longer true
            requestWords_ = {};
            setWalletRole(requestState_, "attention");
            requestState_->setText("A payment that had arrived" + (one.note.isEmpty() ? QString{} : " for " + one.note) + (state.paid ? " is out of its block again: wait before you count on it." : " is no longer there: the network took it back."));
        }
        paidBefore_.insert(one.id, state.paid + state.settled);
    }
    if (!chosen && !all.isEmpty()) requests_->selectRow(0);
    requestAmounts_->follow();
}
void WalletAccountPanel::showAddress(const QString& address, const QString& label, const QString& state)
{
    shownAddress_ = address;
    address_->setText(address.isEmpty() ? QString("—") : walletBreakable(address));
    setWalletRole(addressState_, "quiet");
    addressState_->setText(address.isEmpty() ? QString("Create an address to be paid.")
        : light_ ? QString("This wallet has one address: your mining rewards and payments arrive on it.")
                 : (label.isEmpty() ? QString() : label + " · ") + state);
    copyAddress_->setEnabled(!address.isEmpty());
    copyLink_->setEnabled(!address.isEmpty());
    contactsPage_->presentMe(walletTitle(), address);
}
void WalletAccountPanel::presentAddresses(const QJsonArray& rows)
{
    if (light_ && rows.size() == 1) {
        const auto address = rows.first().toObject().value("address").toString().toUtf8();
        if (!address.isEmpty())
            setProperty("pgn_wallet_protected_address_fingerprint",
                        QString::fromLatin1(QCryptographicHash::hash(address, QCryptographicHash::Sha256).toHex()));
    }
    newAddress_->setVisible(!light_ || rows.isEmpty());
    proveAddress_->setVisible(!light_ && !readOnly_); // the Mining wallet has no such function
    showHint(addressesEmpty_, rows.isEmpty() ? QString(light_ ? "This wallet has no address yet. Set it up to be paid."
                                                              : "No receiving address yet. Create one to be paid.") : QString{});
    const QSignalBlocker quiet(addresses_);
    addresses_->setRowCount(rows.size());
    addresses_->setColumnHidden(3, light_); // the Mining wallet gives no sum per address; History has every payment
    int chosen = -1, proposed = -1;
    bool theirs = false; // an address made for payments, not one of Horizon's own
    for (int at = 0; at < rows.size(); ++at) {
        const auto row = rows[at].toObject();
        const auto amount = pgn::wallet::exactAtomicField(row, "amount");
        const auto label = row.value("label").toString(), address = row.value("address").toString();
        const bool used = light_ || (amount && *amount > 0) || !row.value("txids").toArray().isEmpty();
        const QStringList cells{label.isEmpty() ? QString("—") : label, address, used ? "Used" : internalLabel(label) ? "For Horizon" : "Not used yet",
                                amount ? pgn::wallet::formatAtomicPgn(*amount) : QString("—")};
        for (int column = 0; column < cells.size(); ++column) {
            auto* item = addresses_->item(at, column);
            if (!item) addresses_->setItem(at, column, item = new QTableWidgetItem);
            if (item->text() != cells[column]) item->setText(cells[column]);
            item->setToolTip(plainTip(cells[column]));
            if (column == 0) item->setData(Qt::UserRole, label);
            if (column == 2) item->setForeground(used || internalLabel(label) ? QColor("#9fc4c4") : QColor("#69efc5"));
            if (column == 3) item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        }
        if (address == shownAddress_) chosen = at;
        theirs = theirs || !internalLabel(label);
        if (proposed < 0 && !internalLabel(label) && (light_ || !used)) proposed = at;
    }
    if (chosen < 0 && shownAddress_.isEmpty()) chosen = proposed;
    if (chosen >= 0) {
        addresses_->selectRow(chosen);
        showAddress(addresses_->item(chosen, 1)->text(), addresses_->item(chosen, 0)->data(Qt::UserRole).toString(), addresses_->item(chosen, 2)->text());
    } else if (shownAddress_.isEmpty() && !rows.isEmpty()) {
        addresses_->clearSelection();
        addressState_->setText(theirs ? "Your addresses have all been used. Create a new one, or choose one in the list."
                                      : "Create your first address below. The ones in the list are for Horizon itself: its chat, its public name and its mining.");
    }
    presentRequests();
}
void WalletAccountPanel::showReceivingSetup()
{
    tabs_->setCurrentWidget(receivePage_);
    (newAddress_->isHidden() ? static_cast<QWidget*>(copyAddress_) : generate_)->setFocus(Qt::OtherFocusReason);
}

// ---- History -----------------------------------------------------------------------------------------------------
QWidget* WalletAccountPanel::historyPage()
{
    auto* page = historyPage_ = new QWidget(tabPages(tabs_));
    auto* box = new QVBoxLayout(page);
    box->setContentsMargins(0, 10, 0, 4);
    box->setSpacing(8);
    unanswered_ = new WalletNotice;
    unanswered_->setObjectName("pgn-wallet-history-unanswered");
    unanswered_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
    box->addWidget(unanswered_);
    auto* tools = new QHBoxLayout;
    tools->setSpacing(6);
    kinds_ = new QButtonGroup(this);
    kinds_->setExclusive(true);
    const std::pair<int, const char*> choices[]{{0, "All"}, {int(WalletEntryKind::Received), "Received"}, {int(WalletEntryKind::Sent), "Sent"}, {int(WalletEntryKind::Reward), "Mining rewards"}};
    for (const auto& [id, name] : choices) {
        auto* chip = new ChartChip(name);
        chip->setObjectName(QString("pgn-wallet-history-kind-%1").arg(id));
        chip->setChecked(id == 0);
        kinds_->addButton(chip, id);
        tools->addWidget(chip);
    }
    period_ = new QComboBox;
    period_->setObjectName("pgn-wallet-history-period");
    period_->setAccessibleName("Dates shown");
    period_->setStyleSheet("QComboBox,QComboBox QAbstractItemView{font:13px 'Segoe UI';}"); // without it, a tiny fixed font
    period_->addItems({"All dates", "Today", "Last 7 days", "Last 30 days", "This year", "Choose dates\u2026"});
    tools->addSpacing(6);
    tools->addWidget(period_);
    for (auto** day : {&from_, &to_}) {
        *day = new QDateEdit(day == &from_ ? QDate::currentDate().addMonths(-1) : QDate::currentDate());
        (*day)->setObjectName(day == &from_ ? "pgn-wallet-history-from" : "pgn-wallet-history-to");
        (*day)->setAccessibleName(day == &from_ ? "First day" : "Last day");
        (*day)->setCalendarPopup(true);
        (*day)->setStyleSheet("QDateEdit{font:13px 'Segoe UI';}");
        (*day)->setDisplayFormat("yyyy-MM-dd");
        (*day)->hide();
        tools->addWidget(*day);
    }
    tools->addStretch();
    export_ = new QPushButton("Export\u2026");
    export_->setObjectName("pgn-wallet-history-export");
    export_->setToolTip("Save the entries shown in a table that any spreadsheet opens.");
    search_ = new QLineEdit;
    search_->setObjectName("pgn-wallet-history-search");
    search_->setPlaceholderText("Search a name, note, address, amount\u2026");
    search_->setAccessibleName("Search the history");
    search_->setClearButtonEnabled(true);
    search_->setMaximumWidth(340);
    search_->setMinimumWidth(150);
    tools->addWidget(search_, 1);
    tools->addWidget(export_);
    box->addLayout(tools);
    historyEmpty_ = emptyState("pgn-wallet-history-empty");
    box->addWidget(historyEmpty_);
    historyReceive_ = new QPushButton("Show my address");
    historyReceive_->setObjectName("pgn-wallet-history-receive");
    historyReceive_->hide();
    connect(historyReceive_, &QPushButton::clicked, this, [this] { showReceivingSetup(); });
    box->addWidget(historyReceive_, 0, Qt::AlignLeft);
    auto* row = new QHBoxLayout;
    row->setSpacing(12);
    transactions_ = walletTable({"Date · local", "Type", "Address", "Amount · " + unit_, "State"}, {3});
    transactions_->setObjectName("pgn-wallet-transactions");
    transactions_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    row->addWidget(transactions_, 1);
    entry_ = walletCard();
    entry_->setObjectName("pgn-wallet-entry");
    entry_->setFixedWidth(330);
    auto* card = new QVBoxLayout(entry_);
    card->setContentsMargins(16, 14, 16, 14);
    card->setSpacing(8);
    entryType_ = walletLabel("Choose an entry", "title");
    entryType_->setObjectName("pgn-wallet-entry-type");
    card->addWidget(entryType_);
    entryAmount_ = new QLabel;
    entryAmount_->setObjectName("pgn-wallet-entry-amount");
    entryAmount_->setStyleSheet(walletMonoStyle(20));
    entryAmount_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    card->addWidget(entryAmount_);
    auto* named = new QHBoxLayout;
    entryName_ = walletLabel({}, "value");
    entryName_->setObjectName("pgn-wallet-entry-name");
    named->addWidget(entryName_, 1);
    nameEntry_ = new QPushButton("Save to contacts…");
    nameEntry_->setObjectName("pgn-wallet-name-entry");
    nameEntry_->setProperty("walletRole", "link");
    nameEntry_->setCursor(Qt::PointingHandCursor);
    named->addWidget(nameEntry_);
    card->addLayout(named);
    entryFacts_ = new WalletFacts(78);
    entryState_ = entryFacts_->add("State");
    entryDate_ = entryFacts_->add("Date");
    entryUtc_ = entryFacts_->add("UTC");
    entryLabel_ = entryFacts_->add("Label");
    entryLabel_->setTextFormat(Qt::PlainText);
    entryAddress_ = entryFacts_->add("Address", {}, true);
    entryFee_ = entryFacts_->add("Fee", {}, true);
    entryBlock_ = entryFacts_->add("Block");
    entryId_ = entryFacts_->add("Transaction", {}, true);
    card->addWidget(entryFacts_);
    entryNote_ = new QLineEdit;
    entryNote_->setObjectName("pgn-wallet-entry-note");
    entryNote_->setPlaceholderText("Add a note. Only you see it.");
    entryNote_->setAccessibleName("Private note on this entry");
    entryNote_->setMaxLength(wallet::PaymentJournal::NoteLength);
    card->addWidget(entryNote_);
    auto* after = new QHBoxLayout;
    after->setSpacing(12);
    payAgain_ = new QPushButton("Pay again");
    payAgain_->setObjectName("pgn-wallet-entry-again");
    payAgain_->setToolTip("Fill Send with the same address and the same amount. You review it as any payment.");
    copyProof_ = new QPushButton("Copy proof of payment");
    copyProof_->setObjectName("pgn-wallet-entry-proof");
    copyProof_->setToolTip("The date, the amount, the address and the transaction, ready to be pasted in a message. Your note is not in it.");
    speedUp_ = new QPushButton("Speed up\u2026");
    speedUp_->setObjectName("pgn-wallet-entry-speed-up");
    speedUp_->setToolTip("It waits for its block. Give it a higher fee: the same payment, never a second one.");
    for (auto* button : {speedUp_, payAgain_, copyProof_}) { button->setProperty("walletRole", "link"); button->setCursor(Qt::PointingHandCursor); if (button != speedUp_) after->addWidget(button); }
    after->addStretch();
    card->addLayout(after);
    card->addWidget(speedUp_, 0, Qt::AlignLeft); // a line of its own: the three don't fit side by side
    copyTransaction_ = new QPushButton("Copy transaction ID");
    copyTransaction_->setObjectName("pgn-wallet-copy-transaction");
    showBlock_ = new QPushButton("Show its block in the Explorer");
    showBlock_->setObjectName("pgn-wallet-show-block");
    card->addStretch();
    card->addWidget(copyTransaction_);
    card->addWidget(showBlock_);
    row->addWidget(entry_);
    box->addLayout(row, 1);
    auto* foot = new QHBoxLayout;
    historyStatus_ = walletLabel("Latest wallet entries · newest first · dates in local time", "quiet");
    historyStatus_->setObjectName("pgn-wallet-history-status");
    historyStatus_->setTextFormat(Qt::PlainText);
    foot->addWidget(historyStatus_, 1);
    older_ = new QPushButton("Show older entries");
    older_->setObjectName("pgn-wallet-history-older");
    older_->hide();
    pager_ = new TablePager;
    pager_->setObjectName("pgn-wallet-history-pages");
    pager_->setGapFields(true);
    pager_->onPage = [this](int page) { olderFrom_ = -1; page_ = page; presentPage(); transactions_->scrollToTop(); };
    pager_->hide();
    // It keeps its place while it is away: the table would be measured again each time it comes or goes.
    auto place = pager_->sizePolicy();
    place.setRetainSizeWhenHidden(true);
    pager_->setSizePolicy(place);
    foot->addWidget(older_);
    foot->addWidget(pager_);
    box->addLayout(foot);
    // The order is the one of the whole history, not of the page: the page on screen is made again from its start.
    auto* header = transactions_->horizontalHeader();
    header->setSectionsClickable(true);
    for (int i = 0; i < transactions_->columnCount(); ++i) transactions_->horizontalHeaderItem(i)->setToolTip("Sort the whole history. Click again to turn it round.");
    connect(header, &QHeaderView::sectionClicked, this, [this](int column) {
        sortUp_ = column == sortColumn_ ? !sortUp_ : column == 1 || column == 2; // words from A, the rest from the latest and the largest
        sortColumn_ = column;
        // An arrow of the style would cover the end of the words; the usual order needs none.
        for (int i = 0; i < transactions_->columnCount(); ++i) {
            auto* name = transactions_->horizontalHeaderItem(i);
            auto words = name->text().remove(QStringLiteral(" \u2193")).remove(QStringLiteral(" \u2191"));
            if (i == sortColumn_ && (i || sortUp_)) words += sortUp_ ? QStringLiteral(" \u2191") : QStringLiteral(" \u2193");
            if (name->text() != words) name->setText(words);
        }
        presentHistoryFilter();
    });

    connect(kinds_, &QButtonGroup::idClicked, this, [this](int) { presentHistoryFilter(); });
    exported_ = new WalletExportCard(transactions_);
    states_ = new WalletDayDelegate({3}, transactions_);
    transactions_->setItemDelegate(states_);
    connect(search_, &QLineEdit::textChanged, this, [this] { presentHistoryFilter(); });
    connect(period_, &QComboBox::currentIndexChanged, this, [this](int chosen) {
        for (auto* day : {from_, to_}) day->setVisible(chosen == int(HistoryPeriod::Chosen));
        presentHistoryFilter();
    });
    for (auto* day : {from_, to_}) connect(day, &QDateEdit::dateChanged, this, [this] { presentHistoryFilter(); });
    connect(export_, &QPushButton::clicked, this, [this] { exportHistory(); });
    connect(entryNote_, &QLineEdit::editingFinished, this, [this] { saveNote(); });
    connect(payAgain_, &QPushButton::clicked, this, [this] {
        const auto payment = chosenPayment();
        if (!payment) return;
        tabs_->setCurrentWidget(sendPage_);
        sendPage_->payAgain(*payment);
    });
    connect(speedUp_, &QPushButton::clicked, this, [this] { speedUp(); });
    bindWalletCopy(copyProof_, [this] { const auto payment = chosenProof(); return payment ? paymentProof(*payment, unit_) : QString{}; });
    if (!chooseExport) chooseExport = [this] {
        const auto folder = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
        return QFileDialog::getSaveFileName(this, "Export the history", folder + "/PGN history " + QDate::currentDate().toString(Qt::ISODate) + ".csv", "CSV table (*.csv)");
    };
    connect(transactions_, &QTableWidget::itemSelectionChanged, this, [this] { presentEntry(); });
    bindWalletCopy(copyTransaction_, [this] {
        const auto* item = transactions_->currentRow() < 0 ? nullptr : transactions_->item(transactions_->currentRow(), 0);
        return item ? item->data(HistoryEntry).toJsonObject().value("txid").toString() : QString{};
    });
    connect(nameEntry_, &QPushButton::clicked, this, [this] {
        const auto* item = transactions_->currentRow() < 0 ? nullptr : transactions_->item(transactions_->currentRow(), 0);
        const auto entry = item ? item->data(HistoryEntry).toJsonObject() : QJsonObject{};
        if (!entry.isEmpty()) openContactDialog(this, testnet_, entry.value("address").toString(), entry.value("label").toString());
    });
    connect(showBlock_, &QPushButton::clicked, this, [this] {
        const auto* item = transactions_->currentRow() < 0 ? nullptr : transactions_->item(transactions_->currentRow(), 0);
        const auto hash = item ? item->data(HistoryEntry).toJsonObject().value("blockhash").toString() : QString{};
        if (onShowBlock && !hash.isEmpty()) onShowBlock(hash);
    });
    connect(older_, &QPushButton::clicked, this, [this] {
        olderFrom_ = list_ ? int(list_->rows.size()) : -1;
        if (historyWanted_ != WholeHistory) readOlder(historyWanted_ + HistoryPage);
    });
    presentEntry();
    return page;
}
// The entries already read stay: only what is older is asked.
void WalletAccountPanel::readOlder(int wanted)
{
    historyWanted_ = wanted;
    older_->setEnabled(false);
    if (readingHistory_) return; // the reading on its way goes on to there
    ++pending_;
    startHistory(refreshGeneration_, {read_, {}, historyHave_, false, read_ ? qsizetype(read_->entries.size()) : 0});
}
void WalletAccountPanel::startHistory(quint64 generation, HistoryReading reading)
{
    if (std::exchange(readingHistory_, true)) --pending_;
    reading.turn = ++historyReading_;
    readHistory(generation, std::make_shared<HistoryReading>(std::move(reading)));
}
void WalletAccountPanel::historyFailed(const QString& why)
{
    --pending_;
    readingHistory_ = false;
    older_->setEnabled(true);
    if (!exportTo_.isEmpty()) exported_->failed();
    exportTo_.clear();
    olderFrom_ = -1;
    historyWanted_ = std::max(int(HistoryPage), historyHave_); // the page that failed is asked again, never jumped over
    historyRead_.clear();
    historyStatus_->setText(why);
}
void WalletAccountPanel::readHistory(quint64 generation, std::shared_ptr<HistoryReading> reading)
{
    const QPointer<WalletAccountPanel> weak(this);
    // Core walks the list from its start at each page: larger ones when all of it is wanted, still far below the size
    // that Horizon accepts for an answer.
    const int count = historyWanted_ == WholeHistory ? 2 * HistoryPage : HistoryPage;
    heard_.start();
    request_("listtransactions", walletHistoryParameters(reading->skip, count), [weak, generation, reading, count](QJsonValue value, QString error) {
        if (!weak || weak->refreshGeneration_ != generation || weak->historyReading_ != reading->turn) return;
        if (!error.isEmpty()) {
            weak->historyFailed("History could not refresh: " + saidPlainly(error));
            if (!weak->read_ || weak->read_->entries.empty()) { showHint(weak->historyEmpty_, saidPlainly(error)); showHint(weak->latestEmpty_, saidPlainly(error)); }
            return;
        }
        const auto page = value.toArray();
        if (!value.isArray() || std::any_of(page.begin(), page.end(), [](const QJsonValue& entry) { return !entry.isObject(); }))
            return weak->historyFailed("History response is invalid; the last verified entries are retained.");
        bool settled = reading->joining && !page.isEmpty() && weak->read_;
        if (settled) for (const auto& entry : page) {
            const auto row = entry.toObject();
            if (!walletHistoryDeep(row) || !weak->read_->known.contains(walletHistoryIdentity(row))) { settled = false; break; }
        }
        reading->pages.append(page);
        reading->count += page.size();
        reading->skip += count;
        // The Mining wallet answers with everything it has read; Core answers page by page.
        const bool more = !weak->light_ && page.size() >= count, enough = !more || reading->skip >= weak->historyWanted_;
        settled = settled && more;
        const auto next = [weak, generation, reading] {
            if (!weak->exportTo_.isEmpty()) weak->exported_->page(qint64(reading->count));
            if (weak->historyWanted_ == WholeHistory && !weak->historyHave_) weak->historyStatus_->setText(QString("Reading older entries\u2026 %1 so far").arg(reading->count));
            weak->readHistory(generation, reading);
        };
        if (!settled && !enough) return next();
        const auto done = [weak, generation, reading, settled, more, next](const std::shared_ptr<const WalletHistoryRead>& read) {
            if (!weak || weak->refreshGeneration_ != generation || weak->historyReading_ != reading->turn) return;
            if (read) return weak->historyDone(read, reading->skip, !settled && more);
            reading->joining = false; // once is enough: if it can't be done, all of it is read
            next();
        };
        const auto make = [reading = *reading, settled, former = weak->read_, testnet = weak->testnet_] { return readWalletHistory(reading.base, reading.pages, settled, former, testnet); };
        if (reading->count + (settled && weak->read_ ? qsizetype(weak->read_->entries.size()) : 0) <= HistoryAtOnce) return done(make());
        QThreadPool::globalInstance()->start([make, done] {
            QMetaObject::invokeMethod(QCoreApplication::instance(), [done, read = make()] { done(read); }, Qt::QueuedConnection);
        });
    });
}
void WalletAccountPanel::historyDone(const std::shared_ptr<const WalletHistoryRead>& read, int skip, bool more)
{
    --pending_;
    readingHistory_ = false;
    older_->setEnabled(true);
    historyRead_ = historyKey_;
    historyHave_ = more ? skip : int(WholeHistory);
    const bool same = read_ && read->same;
    if (!same) read_ = read;
    cause_->setEntries(read_->recent);
    // A payment that lost its answer may be among them, new or not; a payment may have been replaced by a faster one.
    const bool followed = followReplaced(read_->follows), found = matchLostPayments() || followed;
    if (followed) sendPage_->presentPeople();
    presentFlow();
    askSeen();
    presentRequests();
    // The same entries again (the Mining wallet is read every five seconds): a long table is not filled anew.
    if (found || !historyShown_ || historyMore_ != more || !same) {
        historyMore_ = more;
        historyShown_ = true;
        presentHistory();
    }
    if (historyMore_ && historyHave_ < historyWanted_ && !readingHistory_) readOlder(historyWanted_); // asked for while the last page came
}
// The Mining wallet's history says how much left, not to whom: Horizon kept it when it sent the payment.
QJsonObject WalletAccountPanel::withPayee(QJsonObject entry) const
{
    if (entry.value("category") != "send" || !entry.value("address").toString().isEmpty()) return entry;
    if (const auto payment = journal_.payment(entry.value("txid").toString())) {
        entry.insert("address", payment->outputs.first().address);
        if (payment->guessed) entry.insert("payee_probable", true);
    }
    return entry;
}
void WalletAccountPanel::presentHistory()
{
    ++listTurn_;
    presentHistoryFilter();
}
WalletHistoryQuery WalletAccountPanel::historyQuery() const
{
    const auto [since, until] = walletPeriod(HistoryPeriod(period_->currentIndex()), QDate::currentDate(), from_->date(), to_->date());
    return {kinds_->checkedId(), search_->text().trimmed().toLower(), wallet::checkAddress(search_->text(), testnet_).script, since, until, sortColumn_, sortUp_};
}
// One piece of work at a time: what is typed meanwhile is asked once, when it is over.
void WalletAccountPanel::presentHistoryFilter()
{
    const auto query = historyQuery();
    if (historyMore_ && (query.text.size() > 1 || query.kind || query.since.isValid() || !query.byDate() || query.ascending)) readWholeHistory(); // what is looked for may be older
    ++historyTurn_;
    if (!read_ || working_) return;
    WalletHistoryWords words;
    const auto list = list_ && listMade_ == listTurn_ ? list_ : nullptr;
    if (!list) {
        words = {book_.contacts(), journal_.notes(), {}, testnet_};
        for (const auto& txid : read_->nameless) if (const auto payment = journal_.payment(txid)) words.payees.insert(txid, {payment->outputs.first().address, payment->guessed});
    }
    const auto work = [read = read_, list, words, query, sought = seek_.isEmpty() ? chosenIdentity_ : seek_] {
        const auto lines = list ? list : listWalletHistory(read, words);
        return HistoryAnswer{lines, findWalletHistory(lines, query, sought)};
    };
    const auto turn = historyTurn_, listTurn = listTurn_;
    if (qsizetype(read_->entries.size()) <= HistoryAtOnce) return historyAnswered(turn, listTurn, work());
    working_ = true;
    const QPointer<WalletAccountPanel> weak(this);
    QThreadPool::globalInstance()->start([weak, work, turn, listTurn, provider = providerGeneration_] {
        QMetaObject::invokeMethod(QCoreApplication::instance(), [weak, answer = work(), turn, listTurn, provider] {
            if (!weak || weak->providerGeneration_ != provider) return; // another wallet: it did not wait for this one
            weak->working_ = false;
            weak->historyAnswered(turn, listTurn, answer);
        }, Qt::QueuedConnection);
    });
}
void WalletAccountPanel::historyAnswered(quint64 turn, quint64 listTurn, const HistoryAnswer& answer)
{
    const bool made = listTurn == listTurn_ && listMade_ != listTurn_;
    if (made) {
        list_ = answer.list; listMade_ = listTurn; // still the right lines, even when another question was asked of them
        if (onAccountReading) onAccountReading(false);
    }
    if (turn != historyTurn_) return presentHistoryFilter();
    const bool another = !found_ || found_->query != answer.found->query, news = !found_ || found_->list != answer.list;
    found_ = answer.found;
    foundTurn_ = turn;
    const auto sought = std::exchange(seek_, {});
    if (!sought.isEmpty()) { if (found_->at >= 0) { page_ = found_->at / HistoryRows; chosenIdentity_ = found_->rows[size_t(found_->at)]->identity; } }
    else if (another) { page_ = 0; olderFrom_ = -1; }
    // The entry being read keeps its place on screen when newer ones push it to the next page.
    else if (page_ && found_->at >= 0 && found_->sought == chosenIdentity_) page_ = found_->at / HistoryRows;
    if (news) {
        if (const auto from = std::exchange(olderFrom_, -1); from >= 0) page_ = from / HistoryRows;
        setProperty("pgn_wallet_history_rows", int(list_->rows.size()));
        presentLatest();
    }
    presentPage();
    if (!sought.isEmpty() && transactions_->currentRow() >= 0) transactions_->scrollToItem(transactions_->item(transactions_->currentRow(), 0));
    if (news) {
        states_->follow(list_->counting);
        presentNews();
        if (const auto txid = std::exchange(showNext_, {}); !txid.isEmpty()) showTransaction(txid);
    }
    if (!exportTo_.isEmpty() && !historyMore_) exportHistory();
}
void WalletAccountPanel::presentLatest()
{
    const auto& rows = list_->rows;
    const int count = int(rows.size());
    for (int i = 0; i < int(latestRows_.size()); ++i) {
        auto& line = latestRows_[size_t(i)];
        const bool there = i < count;
        for (auto* label : {line.type, line.when, line.amount}) label->setVisible(there);
        if (!there) continue;
        const auto& entry = rows[size_t(i)].entry;
        const auto cells = walletHistoryCells(rows[size_t(i)]);
        // A new entry comes in: its line turns. The first reading, or the same entry again, is only written.
        const auto before = std::exchange(line.identity, rows[size_t(i)].identity);
        const auto write = [&](int which, const QString& words) {
            auto* label = which == 0 ? line.type : which == 1 ? line.when : line.amount;
            if (before.isEmpty() || before == line.identity) label->setText(words); else line.rolls[which]->change([&] { label->setText(words); }, 420);
        };
        const auto style = walletMonoStyle(13, walletEntryColor(entry).name());
        if (line.amount->styleSheet() != style) line.amount->setStyleSheet(style);
        write(0, cells[1]);
        write(1, walletWhen(rows[size_t(i)].when));
        write(2, shownMoney(cells[3]));
        line.amount->setToolTip(walletEntryState(entry));
    }
    showHint(latestEmpty_, count ? QString{} : QString("Payments and mining rewards are listed here."));
    showHint(historyEmpty_, count ? QString{} : QString("No transactions yet. Payments you receive or send are listed here."));
    historyReceive_->setVisible(!count);
}
// A page of what was found: only these lines are ever made for the table.
void WalletAccountPanel::presentPage()
{
    if (!found_) return;
    const auto& query = found_->query;
    const auto count = qsizetype(list_->rows.size()), found = qsizetype(found_->rows.size());
    const int pages = std::max(1, int((found + HistoryRows - 1) / HistoryRows));
    page_ = std::clamp(page_, 0, pages - 1);
    const auto first = std::min(found, qsizetype(page_) * HistoryRows), shown = std::min(found - first, qsizetype(HistoryRows));
    const std::vector<const WalletHistoryRow*> rows(found_->rows.begin() + first, found_->rows.begin() + first + shown);
    transactions_->setProperty(HistoryNoDays, !query.byDate());
    {
        const QSignalBlocker quiet(transactions_); // the entry on screen changes once, when the table is whole
        transactions_->setRowCount(int(shown));
        {
            const QuietCells once(transactions_); // the columns are measured once, with the names of the days
            fillWalletHistory(transactions_, rows);
            presentDays(rows);
        }
        const auto wanted = std::ranges::find(rows, chosenIdentity_, &WalletHistoryRow::identity);
        const auto* chosen = transactions_->currentRow() < 0 ? nullptr : transactions_->item(transactions_->currentRow(), 0);
        if (shown && (!chosen || chosen->data(HistoryIdentity).toString() != chosenIdentity_)) transactions_->selectRow(wanted == rows.end() ? 0 : int(wanted - rows.begin()));
    }
    pager_->setPages(page_, pages, true);
    pager_->setVisible(pages > 1);
    older_->setVisible(historyMore_);
    export_->setEnabled(shown > 0 && !writing_);
    if (count) {
        showHint(historyEmpty_, shown ? QString{} : QString(historyMore_
            ? "Nothing matches yet. Older entries are being read\u2026" : "Nothing matches. Clear the search, or choose All and All dates."));
        static const char* const orders[5][2]{{"newest first", "oldest first"}, {"by type, from Z", "by type, from A"}, {"by address or name, from Z", "by address or name, from A"},
                                              {"largest amount first", "smallest amount first"}, {"most confirmed first", "least confirmed first"}};
        // The words say how much of the wallet was looked at: a search in a part of it proves nothing.
        historyStatus_->setText((!query.plain() ? QString("%1 of %2 entries").arg(found).arg(count) : count == 1 ? QString("1 entry") : QString("%1 entries").arg(count)) +
            (historyMore_ ? " read so far" : light_ ? "" : " \u00b7 whole history") + QString(" \u00b7 %1 \u00b7 dates in local time").arg(orders[query.column][query.ascending]));
    }
    presentEntry();
}
// The rest of the list, page after page behind the screen: a search that stops at the first hundred finds nothing old.
void WalletAccountPanel::readWholeHistory()
{
    if (historyWanted_ == WholeHistory || light_) return;
    readOlder(WholeHistory);
}
// The name of a day above its first entry, and what the entries found for it add up to, those not listed yet included.
// Coins that are not in the balance yet, or never will be, are left out of the sum.
void WalletAccountPanel::presentDays(const std::vector<const WalletHistoryRow*>& shown)
{
    const auto today = QDate::currentDate();
    const bool named = found_->query.byDate();
    const QuietCells quiet(transactions_);
    for (int i = 0; i < int(shown.size()); ++i) {
        const auto date = shown[size_t(i)]->day;
        const bool opens = named && (!i || date != shown[size_t(i) - 1]->day);
        const auto day = opens ? found_->days.value(date) : WalletHistoryFound::Day{};
        const auto words = opens ? QVariant(walletDayName(date, today)) : QVariant{}, sum = opens ? QVariant(day.entries > 1 ? walletSignedAmount(day.sum) : QString{}) : QVariant{};
        for (const auto& [column, text] : {std::pair(0, words), std::pair(3, sum)})
            if (auto* cell = transactions_->item(i, column); cell->data(HistoryDay) != text) cell->setData(HistoryDay, text);
        const int height = HistoryRowHeight + (opens ? HistoryDayHeight : 0);
        if (transactions_->rowHeight(i) != height) transactions_->setRowHeight(i, height);
    }
}
void WalletAccountPanel::exportHistory()
{
    if (writing_) return;
    if (exportTo_.isEmpty()) exportTo_ = chooseExport();
    if (exportTo_.isEmpty()) return;
    if (historyMore_) { historyStatus_->setText("Reading older entries\u2026 then the file is written."); return readWholeHistory(); }
    if (!found_ || foundTurn_ != historyTurn_) return; // it is written as soon as they are in the table
    auto path = std::exchange(exportTo_, {});
    if (!path.contains('.')) path += ".csv";
    writeHistory(path);
}
// On another thread: a disk can be slow, and a hundred thousand lines are long to write.
void WalletAccountPanel::writeHistory(const QString& path)
{
    writing_ = true;
    export_->setEnabled(false);
    historyStatus_->setText(QString("Writing %1 entries\u2026").arg(found_->rows.size()));
    exported_->writing(qint64(found_->rows.size()));
    const QPointer<WalletAccountPanel> weak(this);
    QThreadPool::globalInstance()->start([weak, path, found = found_, unit = unit_, provider = providerGeneration_] {
        QList<QJsonObject> entries;
        QHash<QString, QString> names;
        entries.reserve(qsizetype(found->rows.size()));
        for (const auto* row : found->rows) {
            entries.append(row->entry);
            if (!row->name.isEmpty()) names.insert(row->entry.value("address").toString(), row->name);
        }
        const auto fault = wallet::saveWhole(path, walletHistoryCsv(entries, [&](const QString& address) { return names.value(address); }, unit));
        QMetaObject::invokeMethod(QCoreApplication::instance(), [weak, provider, path, fault, count = entries.size(), whole = found->query.plain()] {
            if (!weak) return;
            weak->writing_ = false;
            weak->export_->setEnabled(weak->found_ && !weak->found_->rows.empty());
            if (weak->providerGeneration_ != provider) return; // the words are for the wallet it was written for
            if (fault.isEmpty()) weak->exported_->saved(QFileInfo(path).fileName()); else weak->exported_->failed();
            weak->historyStatus_->setText(fault.isEmpty() ? QString("%1 entries saved in %2. %3Anyone who opens this file can read them.").arg(QString::number(count), QDir::toNativeSeparators(path), weak->light_ ? "" : whole ? "It is the whole history. " : "They were looked for in the whole history. ")
                                                          : "The history could not be saved there. " + fault);
        }, Qt::QueuedConnection);
    });
}
QJsonObject WalletAccountPanel::chosenEntry() const
{
    const int row = transactions_->currentRow();
    return row < 0 || transactions_->isRowHidden(row) ? QJsonObject{} : transactions_->item(row, 0)->data(HistoryEntry).toJsonObject();
}
// As Horizon wrote it, with every recipient; or as Core's own entry tells it, for a payment made elsewhere.
std::optional<wallet::JournalPayment> WalletAccountPanel::chosenPayment() const
{
    const auto entry = chosenEntry();
    const auto txid = entry.value("txid").toString();
    if (entry.value("category") != "send" || txid.isEmpty()) return {};
    if (auto kept = journal_.payment(txid)) return kept;
    return paymentTold(entry);
}
std::optional<wallet::JournalPayment> WalletAccountPanel::chosenProof() const
{
    const auto kept = chosenPayment();
    if (!kept || !kept->guessed) return kept;
    const auto entry = chosenEntry();
    return entry.value("payee_probable").toBool() ? std::nullopt : paymentTold(entry);
}
std::optional<wallet::JournalPayment> WalletAccountPanel::paymentTold(const QJsonObject& entry) const
{
    const auto txid = entry.value("txid").toString(), address = entry.value("address").toString();
    const auto amount = wallet::exactAtomicField(entry, "amount");
    if (!amount || !wallet::checkAddress(address, testnet_).valid()) return {};
    return wallet::JournalPayment{0, txid, walletKey(), QDateTime::fromSecsSinceEpoch(walletHistoryTime(entry)), {}, {}, {{address, std::abs(*amount)}}, {}};
}
void WalletAccountPanel::speedUp()
{
    const auto txid = chosenEntry().value("txid").toString();
    if (txid.isEmpty() || light_ || speeding_) return;
    auto* dialog = new WalletSpeedUpDialog({request_, walletTitle(), unit_, testnet_, [this] { return locked_; },
                                            [this](const QString& problem) { return sendPage_->askPassphrase(problem); }}, txid, book_, journal_, this);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->onLeft = [this, txid](const QString& faster) {
        leaving_.remove(txid); // its first version does not "fail to arrive"
        seen_.remove(txid);
        showNext_ = faster;
        historyRead_.clear();
        pending_ = 0; // what was being read was read before
        contactsPage_->present();
        sendPage_->presentPeople();
        refreshWallet();
    };
    speeding_ = dialog;
    dialog->open();
}
// The line that Horizon keeps of a payment goes with the version of it that lives: the faster one, or the first one when
// a block took it after all.
bool WalletAccountPanel::followReplaced(const QList<WalletHistoryRead::Follow>& follows)
{
    bool moved = false;
    for (const auto& [former, faster, fee] : follows) {
        leaving_.remove(former);
        moved = journal_.replaced(former, faster, fee) || moved;
    }
    return moved;
}
void WalletAccountPanel::saveNote()
{
    if (noteOf_.isEmpty() || entryNote_->text() == journal_.note(noteOf_)) return;
    if (!journal_.setNote(noteOf_, entryNote_->text())) {
        historyStatus_->setText("The note could not be saved: the disk may be full, or another program holds Horizon's list of payments.");
        return;
    }
    presentHistory();
}
void WalletAccountPanel::presentEntry()
{
    const int row = transactions_->currentRow();
    const auto* item = row < 0 || transactions_->isRowHidden(row) ? nullptr : transactions_->item(row, 0);
    const auto entry = item ? item->data(HistoryEntry).toJsonObject() : QJsonObject{};
    chosenIdentity_ = item ? item->data(HistoryIdentity).toString() : QString{};
    const bool there = !entry.isEmpty();
    entryType_->setText(there ? transactions_->item(row, 1)->text() : QString(transactions_->rowCount() ? "Choose an entry" : "The details of a payment show here"));
    entryAmount_->setVisible(there);
    entryFacts_->setVisible(there);
    // A name goes with an address somebody else owns: the one this wallet paid.
    const auto payee = entry.value("category") == "send" ? entry.value("address").toString() : QString{};
    const auto* contact = book_.find(payee);
    nameEntry_->setVisible(there && !contact && wallet::checkAddress(payee, testnet_).valid());
    const auto payment = chosenPayment();
    payAgain_->setVisible(payment && !readOnly_);
    // The Mining wallet shows a payment once it is in a block: there is nothing left to hurry then.
    speedUp_->setVisible(!light_ && !readOnly_ && entry.value("category") == "send" && entry.value("confirmations").toInteger(-1) == 0 && !walletEntryVoid(entry));
    entryName_->setVisible(there && (contact || entry.value("payee_probable").toBool()));
    if (entryName_->isVisibleTo(entry_)) entryName_->setText((entry.value("payee_probable").toBool() ? QString("Probably to <b>%1</b>: found by its amount and its hour") : QString("To <b>%1</b>")).arg(contact ? contact->name.toHtmlEscaped() : QString("this address")));
    // A payment matched by its likeness proves nothing, unless the wallet itself names the one it paid.
    const bool probable = entry.value("payee_probable").toBool();
    copyProof_->setVisible(chosenProof().has_value());
    // The note of the entry one leaves is kept, and a note being typed is never replaced by a refresh of the list.
    entryNote_->setVisible(there);
    if (const auto txid = entry.value("txid").toString(); txid != noteOf_) {
        if (!noteOf_.isEmpty() && entryNote_->hasFocus() && entryNote_->text() != journal_.note(noteOf_) && journal_.setNote(noteOf_, entryNote_->text()))
            QTimer::singleShot(0, this, [this] { presentHistory(); }); // its line, and the table taken away, show the new note
        noteOf_ = txid;
        entryNote_->setText(journal_.note(txid));
    } else if (!entryNote_->hasFocus()) entryNote_->setText(journal_.note(txid));
    copyTransaction_->setVisible(there);
    const auto hash = entry.value("blockhash").toString();
    showBlock_->setVisible(there && onShowBlock && !hash.isEmpty());
    if (!there) return;
    entryAmount_->setText(shownMoney(transactions_->item(row, 3)->text()) + " " + unit_);
    const auto style = walletMonoStyle(18, walletEntryColor(entry).name());
    if (entryAmount_->styleSheet() != style) entryAmount_->setStyleSheet(style);
    const auto confirmations = entry.value("confirmations").toInteger();
    entryFacts_->present(entryState_, walletEntryState(entry) == "Replaced" ? QString("Replaced by a payment with a higher fee")
        : entry.value("category") == "immature"
        ? "It can be spent " + walletClockWords(QDateTime::currentSecsSinceEpoch() + qint64((walletRewardConfirmations() - confirmations) * flow_->model().blockSeconds()))
        : confirmations > 0 ? (confirmations == 1 ? QString("1 confirmation") : QString("%1 confirmations").arg(confirmations)) : walletEntryState(entry));
    const auto when = walletHistoryTime(entry);
    entryFacts_->present(entryDate_, when ? walletWhen(when) : QString{});
    entryFacts_->present(entryUtc_, when ? QDateTime::fromSecsSinceEpoch(when).toUTC().toString("yyyy-MM-dd HH:mm:ss") : QString{});
    entryFacts_->present(entryLabel_, entry.value("label").toString());
    entryFacts_->present(entryAddress_, walletBreakable(entry.value("address").toString()));
    const auto fee = pgn::wallet::exactAtomicField(entry, "fee");
    entryFacts_->present(entryFee_, fee ? shownMoney(pgn::wallet::formatAtomicPgn(*fee < 0 ? -*fee : *fee)) : QString{});
    const auto height = entry.value("blockheight");
    entryFacts_->present(entryBlock_, height.isDouble() ? QString::number(height.toInteger()) : QString{});
    entryFacts_->present(entryId_, walletBreakable(entry.value("txid").toString()));
}

// ---- The wallet on screen ----------------------------------------------------------------------------------------
void WalletAccountPanel::setMiningWalletPresent(bool present) { miningPresent_ = present; presentIdentity(); }
void WalletAccountPanel::presentIdentity()
{
    title_->setText(walletTitle());
    sendPage_->describe(walletKey(), walletTitle(), locked_ && !light_, readOnly_);
    backup_->setVisible(!light_ && onBackup && property("pgn_wallet_account_observed").toBool());
    if (light_) {
        about_->setText("Your mining rewards arrive here. A backup of the PGN Core wallet doesn't contain this wallet.");
        return;
    }
    QString text = miningPresent_ ? QString("This computer's own PGN Core. Mining rewards go to your Mining wallet, which a backup of this wallet doesn't contain.")
                                  : QString("The wallet of this computer's own PGN Core.");
    if (lastBackup && property("pgn_wallet_account_observed").toBool()) {
        const auto last = lastBackup(walletName_);
        text += last.isEmpty() ? QString(" <span style='color:#ffad4a'>No backup made with Horizon yet.</span>") : " Last backup: " + last.toHtmlEscaped() + ".";
    }
    about_->setText(text);
}
void WalletAccountPanel::updateProviderControls()
{
    unlock_->hide();
    lock_->hide();
    passphrase_->hide();
    count_->hide();
    protection_->hide();
    label_->setVisible(!light_);
    pendingCaption_->setVisible(!light_);
    balances_[1]->setVisible(!light_);
    confirmedOnly_->setVisible(light_);
    generate_->setText(light_ ? "Set up receiving address" : "Create");
    generate_->setEnabled(true);
    setProperty("pgn_wallet_account_provider", light_ ? "protected" : "core");
    presentIdentity();
}
void WalletAccountPanel::selectProvider(WalletAccountRequest request, std::function<bool()> ready, bool light)
{
    request_ = std::move(request);
    ready_ = std::move(ready);
    light_ = light;
    resetDisplayedWallet();
}
void WalletAccountPanel::resetDisplayedWallet()
{
    ++refreshGeneration_;
    ++providerGeneration_;
    pending_ = 0;
    readingHistory_ = working_ = false;
    sums_.reset();
    earnings_->setScripts({});
    // The Mining wallet's own history stops at its latest entries: its bars lead nowhere, and do not pretend to.
    letEarningsOpen();
    locked_ = readOnly_ = historyMore_ = historyShown_ = false;
    walletName_.clear();
    historyKey_.clear();
    historyRead_.clear();
    historyWanted_ = HistoryPage;
    historyHave_ = 0;
    ++historyTurn_; // what is being looked for is for the former wallet
    ++listTurn_;
    read_.reset();
    list_.reset();
    found_.reset();
    if (onAccountReading) onAccountReading(true);
    page_ = 0;
    olderFrom_ = -1;
    seek_.clear();
    chosenIdentity_.clear();
    pager_->hide();
    unansweredShown_ = 0;
    unanswered_->hide();
    news_->hide();
    requestWords_ = {}; // a sum of the former wallet does not come back with the others
    requestState_->clear();
    leaving_.clear();
    tabs_->setTabText(tabs_->indexOf(historyPage_), "History");
    seen_.clear();
    asking_.clear();
    held_.clear();
    missing_.clear();
    flow_->forget();
    setProperty("pgn_wallet_account_observed", false);
    setProperty("pgn_wallet_balance_known", false);
    setProperty("pgn_wallet_protected_address_fingerprint", QVariant{});
    updateProviderControls();
    label_->clear();
    sendPage_->setWallet({request_, walletKey(), walletTitle(), light_, false, false});
    search_->clear();
    period_->setCurrentIndex(0);
    exportTo_.clear();
    showNext_.clear();
    delete speeding_; // a payment of the former wallet is not signed any more; one that is leaving is still written down
    noteOf_.clear();
    kinds_->button(0)->setChecked(true);
    addresses_->setRowCount(0);
    requests_->setRowCount(0);
    paidBefore_.clear();
    requestAmounts_->forget();
    requestState_->clear();
    askAmount_->clear();
    askNote_->clear();
    transactions_->setRowCount(0);
    showAddress({}, {}, {});
    addressState_->clear();
    for (auto* balance : balances_) balance->setText("— " + unit_);
    for (auto& sum : drawn_) sum.reset();
    cause_->forget();
    states_->forget();
    protection_->forget();
    exported_->forget();
    for (auto& line : latestRows_) { line.identity.clear(); for (auto* roll : line.rolls) roll->movement().finish(); }
    for (const auto& line : latestRows_) for (auto* text : {line.type, line.when, line.amount}) text->hide();
    presentEntry();
    showHint(balanceHint_, "Reading the selected wallet…");
    for (auto* label : {addressesEmpty_, historyEmpty_, latestEmpty_}) showHint(label, Reading);
    showHint(account_, "Reading the selected wallet…");
    refreshWallet();
}
void WalletAccountPanel::presentInfo(const QJsonObject& data)
{
    const bool encrypted = encrypted_ = data.contains("unlocked_until");
    locked_ = encrypted && data.value("unlocked_until").toInteger() == 0;
    const bool watching = data.contains("private_keys_enabled") && !data.value("private_keys_enabled").toBool();
    walletName_ = light_ ? QString{} : data.value("walletname").toString();
    readOnly_ = watching;
    showHint(account_, data.value("account_status").toString()); // the Mining wallet says what it is doing
    if (!light_) {
        protection_->setText(watching ? "Read only" : locked_ ? "Locked" : encrypted ? "Unlocked" : "Not encrypted");
        setWalletRole(protection_, watching || locked_ ? "chip" : "chip-attention");
        protection_->tell(watching || !encrypted ? WalletLockChip::Lock::None : locked_ ? WalletLockChip::Lock::Closed : WalletLockChip::Lock::Open);
        protection_->setToolTip(watching ? "This wallet watches addresses: it holds no private key and can't send."
            : locked_ ? "Its passphrase is asked before it sends." : encrypted ? "It can send without asking its passphrase until it locks again."
                      : "Anyone who opens this wallet's file can spend its coins.");
        const auto transactions = data.value("txcount").toInteger();
        count_->setText(transactions == 1 ? QString("1 transaction") : QString("%1 transactions").arg(transactions));
        const auto block = data.value("lastprocessedblock");
        historyKey_ = block.isObject() ? QString("%1 %2").arg(transactions).arg(block.toObject().value("hash").toString()) : QString{};
    }
    protection_->setVisible(!light_);
    count_->setVisible(!light_);
    unlock_->setVisible(!light_ && locked_);
    lock_->setVisible(!light_ && encrypted && !locked_);
    passphrase_->setText(encrypted ? "Change passphrase…" : "Set a passphrase…");
    passphrase_->setToolTip(encrypted ? "Replace the passphrase of this wallet." : "Ask for a passphrase before this wallet sends coins.");
    passphrase_->setVisible(!light_ && !watching && !wallet::signsForTheNode(walletName_));
    setProperty("pgn_wallet_account_observed", true);
    sendPage_->setSavedPayment(data.value("payment_pending").toBool());
    presentIdentity();
    contactsPage_->present();
    journal_.writeOwed();
    sendPage_->lookForLost();
    // A held file may have refused what the history had just told: it is asked again without waiting for a block.
    if (!historyShown_) presentUnanswered();
    else if (matchLostPayments()) presentHistory();
}
void WalletAccountPanel::hideAmounts(bool hidden)
{
    walletAmountsHidden() = hidden;
    QSettings().setValue("wallet/hide_amounts", hidden);
    if (onAccountReading) onAccountReading(false);
    drawBalances();
    if (found_) { presentLatest(); presentPage(); }
    presentRequests();
    if (requestWords_) requestState_->setText(requestWords_());
    for (auto* notice : {news_, unanswered_}) notice->redraw();
    for (auto* table : {addresses_, transactions_, requests_}) table->viewport()->update();
    flow_->redraw();
    sendPage_->redraw();
    contactsPage_->present();
    earnings_->redraw();
}
void WalletAccountPanel::presentBalances(const QJsonObject& mine)
{
    sums_ = mine;
    readWalletRewardConfirmations(mine);
    immatureCaption_->setToolTip(immatureTip());
    drawBalances();
    cause_->setBalance(pgn::wallet::exactAtomicField(mine, "trusted"));
    bool complete = true;
    for (const auto* key : {"trusted", "untrusted_pending", "immature"}) {
        // The Mining wallet reads confirmed blocks only: it has no pending sum, and that is not a fault.
        const auto amount = pgn::wallet::exactAtomicField(mine, key);
        if (!light_ || key != QLatin1String("untrusted_pending")) complete &= amount && *amount >= 0;
    }
    // Alex 13 Dec 2026: no "Nothing received yet" line. Without an address yet, the status line says what to do.
    showHint(balanceHint_, complete || light_ ? QString{} : QString("The node did not give exact balances. Nothing is shown rather than a guess."));
    sendPage_->setAvailable(complete || light_ ? pgn::wallet::exactAtomicField(mine, "trusted") : std::nullopt);
    flow_->setSums(pgn::wallet::exactAtomicField(mine, "trusted"), pgn::wallet::exactAtomicField(mine, "immature"));
    setProperty("pgn_wallet_balance_known", complete);
    if (onAccountReading) onAccountReading(false);
    if (!complete && !light_) showHint(account_, "Exact native wallet balances are unavailable");
}
// The figures alone, covered or not. Whether they still hold is said when they are read, never here.
void WalletAccountPanel::drawBalances()
{
    const bool hidden = walletAmountsHidden();
    hide_->setText(hidden ? "Show amounts" : "Hide amounts");
    if (hidden) cause_->cover();
    if (!sums_) return;
    const QStringList keys{"trusted", "untrusted_pending", "immature"};
    for (int i = 0; i < 3; ++i) {
        const auto amount = pgn::wallet::exactAtomicField(*sums_, keys[i]);
        const auto words = !amount ? "— " + unit_ : hidden && i == 0 ? QStringLiteral("<span style='font-size:%1px'>%2</span>").arg(WalletBalancePx).arg(shownMoney({})) : i == 0 ? walletAmountHtml(*amount, unit_, WalletBalancePx, 28)
                                                              : shownMoney(pgn::wallet::formatAtomicPgn(*amount)) + " " + unit_;
        // Money on its way is the one figure worth a warning colour.
        if (i == 1) {
            const auto style = WalletFigureStyle(amount && *amount > 0);
            if (balances_[i]->styleSheet() != style) balances_[i]->setStyleSheet(style);
        }
        const auto write = [&] { balances_[i]->setText(words); };
        const auto before = std::exchange(drawn_[i], amount);
        if (before && amount && *before != *amount) rolls_[i]->change(write); else write();
        if (i == 0) balances_[0]->setAccessibleName(hidden ? QString("Available: hidden") : amount ? "Available " + pgn::wallet::formatAtomicPgn(*amount) + " " + unit_ : QString("Available: unknown"));
    }
}
// The wallet view above keeps the state of the link to the node.
QString WalletAccountPanel::nodeTrouble()
{
    const QObject* view = this;
    while (view && !view->property("pgn_core_link_state").isValid()) view = view->parent();
    return view ? NodePresence::trouble(node_.observe(view), {}) : QString{};
}
// Every script of the wallet on screen: the Explorer keeps each reward with the one it pays.
void WalletAccountPanel::presentScripts()
{
    QStringList scripts;
    for (int i = 0; i < addresses_->rowCount(); ++i)
        if (const auto script = wallet::addressScript(addresses_->item(i, 1)->text(), testnet_ ? core::PgnTestnetAddressPolicy() : core::BasePgnAddressPolicy()); !script.isEmpty() && !scripts.contains(script)) scripts.append(script);
    scripts.sort();
    earnings_->setScripts(scripts);
    earnings_->refresh();
    if (scripts_ != scripts) {
        scripts_ = scripts;
        if (onAccountReading) onAccountReading(false);
    }
}
void WalletAccountPanel::refreshWallet()
{
    sendPage_->finishInterrupted();
    // An answer cut short for want of memory is not waited for for ever.
    if (pending_ && heard_.isValid() && heard_.elapsed() < sendPage_->unheardMs) return;
    older_->setEnabled(true);
    heard_.start();
    if (!ready_()) {
        // Nothing can be read: say so instead of leaving bare dashes.
        if (!property("pgn_wallet_account_observed").toBool())
            showHint(balanceHint_, (nodeTrouble().isEmpty() ? QString("Waiting for the node") : nodeTrouble()) + ". Your balance appears here as soon as it answers.");
        return;
    }
    pending_ = 4;
    readingHistory_ = false; // those before it are not listened to any more
    const auto generation = ++refreshGeneration_;
    const QPointer<WalletAccountPanel> weak(this);
    const auto current = [weak, generation] { return weak && weak->refreshGeneration_ == generation; };
    const auto unreadable = [weak](const QString& error) {
        showHint(weak->account_, saidPlainly(error));
        weak->sendPage_->setAvailable({});
        weak->setProperty("pgn_wallet_balance_known", false);
    };
    request_("getwalletinfo", {}, [weak, current, unreadable, generation](QJsonValue value, QString error) {
        if (!current()) return;
        --weak->pending_;
        if (error.isEmpty()) weak->presentInfo(value.toObject());
        else unreadable(error);
        if (weak->light_) return;
        // Core's list is read again only when a transaction or a block changed it, or when the user asks.
        if (!error.isEmpty() || (!weak->historyKey_.isEmpty() && weak->historyKey_ == weak->historyRead_ && weak->historyHave_ >= weak->historyWanted_)) { --weak->pending_; return; }
        // A long history read whole is not read whole again at each block.
        weak->startHistory(generation, {{}, {}, 0, weak->historyWanted_ == WholeHistory && weak->historyHave_ == WholeHistory && weak->read_ && !weak->read_->entries.empty()});
    });
    request_("getbalances", {}, [weak, current, unreadable](QJsonValue value, QString error) {
        if (!current()) return;
        --weak->pending_;
        if (error.isEmpty()) return weak->presentBalances(value.toObject().value("mine").toObject());
        unreadable(error);
        // A figure that is no longer fresh never passes for today's balance.
        showHint(weak->balanceHint_, weak->balances_[0]->text().startsWith(QChar(0x2014)) ? QString("The wallet could not be read, so no balance is shown.")
                                                                                          : QString("Last known balance: the wallet could not be read just now."));
    });
    if (light_) startHistory(generation, {});
    request_("listreceivedbyaddress", {0, true}, [weak, current](QJsonValue value, QString error) {
        if (!current()) return;
        --weak->pending_;
        if (error.isEmpty()) weak->presentAddresses(value.toArray());
        weak->presentScripts();
    });
}
void WalletAccountPanel::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    // On a narrow window the sum and the list keep the room; the same entries stay in History.
    latest_->setVisible(width() >= 1000);
    entry_->setVisible(width() >= 1000);
    // Six tabs of the usual width take 960 pixels: below that, each is as wide as its name, and none is cut.
    const QString tight = width() < 1020 ? "QTabBar::tab{min-width:0;padding:4px 14px;}" : "";
    if (tabs_->tabBar()->styleSheet() != tight) tabs_->tabBar()->setStyleSheet(tight);
}
}
