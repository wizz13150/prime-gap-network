#include "ui/wallet_account_panel.h"
#include "ui/loading_outline.h"
#include "ui/network_metrics_view.h"
#include "ui/render/chart_chip.h"
#include "ui/wallet_history_view.h"
#include "wallet/currency_units.h"
#include <QButtonGroup>
#include <QCryptographicHash>
#include <QHeaderView>
#include <QInputDialog>
#include <QLineEdit>
#include <QSet>
#include <QTabWidget>
#include <QTableWidget>
#include <algorithm>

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
// Horizon's own addresses serve its features; they are never proposed to be paid on.
bool internalLabel(const QString& label) { return label.startsWith(QStringLiteral("Horizon ")); }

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
    protection_ = new QLabel;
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
    backup_ = new QPushButton("Back up wallet…");
    backup_->setObjectName("pgn-wallet-back-up");
    backup_->setToolTip("Save a copy of this PGN Core wallet to a file.");
    refresh_ = new QPushButton("Refresh wallet");
    for (auto* button : {unlock_, lock_, backup_, refresh_}) identity->addWidget(button, 0, Qt::AlignVCenter);
    box->addLayout(identity);

    tabs_ = new QTabWidget;
    tabs_->addTab(balancesPage(metrics), "Balances");
    tabs_->addTab(sendPage(), "Send");
    tabs_->addTab(receivePage(), "Receive");
    contactsPage_ = new WalletContactsPage(book_);
    contactsPage_->setUnit(unit_);
    contactsPage_->onPay = [this](const QString& address) { payTo(address); };
    contactsPage_->onSee = [this](const QString& address) {
        kinds_->button(0)->click();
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
    box->addWidget(tabs_, 1);

    connect(tabs_, &QTabWidget::currentChanged, this, [this](int) { refreshWallet(); });
    connect(refresh_, &QPushButton::clicked, this, [this] { asked_ = true; historyRead_.clear(); refreshWallet(); });
    new LoadingOutline(refresh_, [this] {
        if (!pending_) asked_ = false;
        const bool first = !property("pgn_wallet_account_observed").toBool();
        return first && !ready_() ? QString("Waiting for the node\u2026")
            : pending_ && (first || asked_) ? QString("Reading the wallet\u2026") : QString{};
    });
    connect(unlock_, &QPushButton::clicked, this, [this] { openWithPassphrase(); });
    connect(lock_, &QPushButton::clicked, this, [this] {
        const QPointer<WalletAccountPanel> weak(this);
        request_("walletlock", {}, [weak](QJsonValue, QString error) {
            if (!weak) return;
            if (!error.isEmpty()) showHint(weak->account_, error);
            weak->refreshWallet();
        });
    });
    connect(backup_, &QPushButton::clicked, this, [this] { if (onBackup) onBackup(walletName_); });
    showAddress({}, {}, {});
    // A contact added, renamed or deleted shows at once in every page.
    book_.watch(this, [this] { checkPayment(); if (historyShown_) presentHistory(); });
    updateProviderControls();
    clock_.setInterval(5000);
    connect(&clock_, &QTimer::timeout, this, [this] { if (isVisible()) refreshWallet(); });
    clock_.start();
}

int WalletAccountPanel::pageCount() const { return tabs_->count(); }
void WalletAccountPanel::showHint(QLabel* label, const QString& text)
{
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
    auto* page = new QWidget;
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
    first->addWidget(caption, 1);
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
    sumsBox->addStretch();
    auto* row = new QHBoxLayout;
    row->setSpacing(8);
    for (int i = 1; i < 3; ++i) {
        auto* name = new QLabel(i == 1 ? "Pending" : "Immature");
        name->setStyleSheet(WalletCaptionStyle());
        name->setToolTip(i == 1 ? "Received, but not yet confirmed by a block."
                                : "Mining rewards the network has not released yet: a reward can be spent from its 101st confirmation.");
        balances_[i] = new QLabel("— " + unit_);
        balances_[i]->setObjectName(i == 1 ? "pgn-wallet-balance-pending" : "pgn-wallet-balance-immature");
        balances_[i]->setStyleSheet(WalletFigureStyle());
        balances_[i]->setTextInteractionFlags(Qt::TextSelectableByMouse);
        if (i == 1) pendingCaption_ = name;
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
    latestBox->addLayout(grid);
    latestEmpty_ = walletLabel(Reading);
    latestBox->addWidget(latestEmpty_);
    latestBox->addStretch();
    top->addWidget(latest_, 9);
    box->addLayout(top);
    box->addWidget(createNetworkMetricsView(metrics), 1);

    connect(goSend, &QPushButton::clicked, this, [this] { tabs_->setCurrentWidget(send_page_); recipient_->setFocus(Qt::OtherFocusReason); });
    connect(goReceive, &QPushButton::clicked, this, [this] { showReceivingSetup(); });
    connect(all, &QPushButton::clicked, this, [this] { tabs_->setCurrentWidget(historyPage_); });
    return page;
}

// ---- Send --------------------------------------------------------------------------------------------------------
QWidget* WalletAccountPanel::sendPage()
{
    auto* page = send_page_ = new QWidget;
    auto* whole = new QVBoxLayout(page);
    whole->setContentsMargins(0, 12, 0, 4);
    whole->setSpacing(12);
    auto* row = new QHBoxLayout;
    row->setSpacing(12);
    auto* form = walletCard();
    auto* box = new QVBoxLayout(form);
    box->setContentsMargins(18, 16, 18, 18);
    box->setSpacing(6);
    auto* recipientCaption = walletLabel("Recipient", "title");
    box->addWidget(recipientCaption);
    recipient_ = new QLineEdit;
    recipient_->setObjectName("pgn-wallet-recipient");
    recipient_->setPlaceholderText("Name of a contact, or " + unit_ + " address");
    recipientBadge_ = recipient_->addAction(QIcon{}, QLineEdit::LeadingPosition);
    recipientBadge_->setVisible(false);
    payees_ = new PayeeCompleter(book_, this);
    recipient_->setCompleter(payees_);
    recipient_->setClearButtonEnabled(true);
    recipient_->setMaxLength(256);
    recipientCaption->setBuddy(recipient_);
    box->addWidget(recipient_);
    recipientState_ = walletLabel({}, "quiet");
    recipientState_->setObjectName("pgn-wallet-recipient-state");
    recipientState_->setTextFormat(Qt::PlainText);
    box->addWidget(recipientState_);
    box->addSpacing(8);
    auto* amountCaption = walletLabel("Amount in " + unit_, "title");
    box->addWidget(amountCaption);
    amount_ = new QLineEdit;
    amount_->setObjectName("pgn-wallet-amount");
    amount_->setPlaceholderText("0.0");
    amount_->setMaxLength(64);
    amountCaption->setBuddy(amount_);
    box->addWidget(amount_);
    sendAvailable_ = walletLabel("Available to send: — " + unit_, "quiet");
    sendAvailable_->setObjectName("pgn-wallet-send-available");
    box->addWidget(sendAvailable_);
    box->addSpacing(10);
    auto* actions = new QHBoxLayout;
    actions->setSpacing(12);
    send_ = new QPushButton("Review payment…");
    send_->setObjectName("pgn-wallet-review-payment");
    send_->setEnabled(false);
    send_->setProperty("pgn_primary", true);
    actions->addWidget(send_);
    retry_ = new QPushButton("Retry saved payment");
    retry_->hide();
    actions->addWidget(retry_);
    actions->addWidget(walletLabel("Nothing leaves the wallet before you confirm the review."), 1);
    box->addLayout(actions);
    sendMessage_ = walletLabel({}, "note");
    sendMessage_->setObjectName("pgn-wallet-send-message");
    sendMessage_->setTextFormat(Qt::PlainText);
    sendMessage_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    sendMessage_->hide();
    box->addSpacing(6);
    box->addWidget(sendMessage_);
    auto* after = new QHBoxLayout;
    copySent_ = new QPushButton("Copy transaction ID");
    seeSent_ = new QPushButton("See it in History");
    nameSent_ = new QPushButton("Save to contacts…");
    nameSent_->setObjectName("pgn-wallet-name-sent");
    for (auto* button : {nameSent_, copySent_, seeSent_}) { button->hide(); after->addWidget(button); }
    after->addStretch();
    box->addLayout(after);
    row->addWidget(form, 13, Qt::AlignTop);

    auto* summary = walletCard();
    auto* summaryBox = new QVBoxLayout(summary);
    summaryBox->setContentsMargins(18, 16, 18, 16);
    summaryBox->setSpacing(12);
    summaryBox->addWidget(walletLabel("This payment", "title"));
    paymentFacts_ = new WalletFacts;
    fromFact_ = paymentFacts_->add("From");
    fromFact_->setObjectName("pgn-wallet-send-from");
    fromFact_->setTextFormat(Qt::PlainText);
    toFact_ = paymentFacts_->add("To", "—", true);
    amountFact_ = paymentFacts_->add("Amount", "—", true);
    paymentFacts_->add("Network fee", "Shown in the review");
    leftFact_ = paymentFacts_->add("Left after", "—", true);
    summaryBox->addWidget(paymentFacts_);
    row->addWidget(summary, 9, Qt::AlignTop);
    whole->addLayout(row);
    people_ = new PayeePanel(book_, journal_, unit_);
    people_->onChoose = [this](const QString& address) { payTo(address); };
    people_->onAgain = [this](const wallet::JournalPayment& payment) { payTo(payment.outputs.first().address, payment.outputs.first().amount); };
    people_->onContacts = [this] { tabs_->setCurrentWidget(contactsPage_); if (book_.contacts().isEmpty()) contactsPage_->create(); };
    whole->addWidget(people_, 1);

    connect(recipient_, &QLineEdit::textChanged, this, [this] { checkPayment(); });
    connect(amount_, &QLineEdit::textChanged, this, [this] { checkPayment(); });
    connect(recipient_, &QLineEdit::returnPressed, this, [this] { resolveRecipient(); amount_->setFocus(); });
    connect(recipient_, &QLineEdit::editingFinished, this, [this] { resolveRecipient(); });
    connect(nameSent_, &QPushButton::clicked, this, [this] { openContactDialog(this, testnet_, sentTo_, {}, [this](const wallet::Contact&) { nameSent_->hide(); }); });
    connect(amount_, &QLineEdit::returnPressed, this, [this] { if (send_->isEnabled()) reviewPayment(); });
    connect(send_, &QPushButton::clicked, this, [this] { reviewPayment(); });
    connect(retry_, &QPushButton::clicked, this, [this] {
        const auto provider = providerGeneration_;
        const QPointer<WalletAccountPanel> weak(this);
        request_("retryPayment", {}, [weak, provider](QJsonValue value, QString error) {
            if (!weak || weak->providerGeneration_ != provider) return;
            if (!error.isEmpty()) weak->showSendMessage(error, "note");
            else if (value.isString() && !value.toString().isEmpty()) {
                // The saved payment is the one that had no answer.
                const auto waiting = weak->journal_.unanswered(weak->walletKey());
                weak->paymentSent(value.toString(), waiting.isEmpty() ? 0 : waiting.first().id, waiting.isEmpty() ? QString{} : waiting.first().outputs.first().address);
            }
            weak->refreshWallet();
        });
    });
    bindWalletCopy(copySent_, [this] { return sentTransaction_; });
    connect(seeSent_, &QPushButton::clicked, this, [this] {
        search_->clear();
        kinds_->button(0)->click();
        tabs_->setCurrentWidget(historyPage_);
        for (int i = 0; i < transactions_->rowCount(); ++i)
            if (transactions_->item(i, 0)->data(HistoryEntry).toJsonObject().value("txid") == sentTransaction_) { transactions_->selectRow(i); break; }
    });
    checkPayment();
    return page;
}
// Someone who typed a name and pressed Enter, or went on to the amount, meant that contact.
void WalletAccountPanel::resolveRecipient()
{
    const auto typed = recipient_->text().trimmed(), address = payees_->resolved(typed);
    if (!address.isEmpty() && address != recipient_->text()) recipient_->setText(address);
}
void WalletAccountPanel::payTo(const QString& address, std::optional<qint64> amount)
{
    tabs_->setCurrentWidget(send_page_);
    sentTransaction_.clear();
    showSendMessage({}, "note");
    recipient_->setText(address);
    if (amount) amount_->setText(pgn::wallet::formatAtomicPgn(*amount, true));
    amount_->setFocus(Qt::OtherFocusReason);
    amount_->selectAll();
}
// Known at once, without the node; the wallet that pays checks the address again before the review.
void WalletAccountPanel::presentRecipient()
{
    const auto text = recipient_->text().trimmed();
    const auto check = wallet::checkAddress(text, testnet_);
    const auto say = [this](const QString& state, const char* role) { setWalletRole(recipientState_, role); recipientState_->setText(state); };
    const auto* contact = book_.find(text);
    recipientBadge_->setVisible(contact);
    if (contact) recipientBadge_->setIcon(contactBadge(contact->name, contact->color, 20));
    if (check.state == wallet::AddressState::Empty)
        return say(book_.contacts().isEmpty() ? "Paste the address you were given." : "Type a name you saved, or paste an address.", "quiet");
    if (!check.valid()) {
        if (check.state != wallet::AddressState::NotAnAddress) return say(book_.fault({"\u2013", text}), "attention");
        const auto meant = payees_->resolved(text);
        return say(!meant.isEmpty() ? "Press Enter to choose " + book_.nameOf(meant) + "."
                                    : "Not an address, and not the name of a contact. Choose one in the list, or paste an address.", meant.isEmpty() ? "attention" : "quiet");
    }
    if (const auto waiting = waitingPayment(text); !waiting.isEmpty())
        return say("A payment to this address had no answer (" + waiting + "). It may have left: look in History before you pay again.", "attention");
    if (contact) return say("\u2713 " + contact->name + " · in your contacts", "good");
    if (const auto twin = book_.likeness(text))
        return say("Careful: this address starts and ends like " + twin.of + ", but it is another one.", "attention");
    const auto before = journal_.paid(check.script);
    say(QString("\u2713 Valid %1 address · ").arg(testnet_ ? "testnet" : "mainnet") +
        (before.times ? "last paid " + walletWhen(before.last.toSecsSinceEpoch()) : QString("never paid from Horizon")), "good");
}
void WalletAccountPanel::checkPayment()
{
    const auto recipient = recipient_->text().trimmed(), text = amount_->text().trimmed();
    presentRecipient();
    const auto number = pgn::wallet::parsePgnTransfer(text);
    const bool amountGood = number && *number > 0 && *number <= available_;
    QString fault;
    if (!text.isEmpty() && !amountGood)
        fault = text.contains(',') ? QString("Use a point for the decimals, and no space.")
            : !number || *number <= 0 ? QString("Enter an amount above zero, with at most 10 decimals.")
                                      : "More than the " + pgn::wallet::formatAtomicPgn(available_) + " " + unit_ + " available.";
    setWalletRole(sendAvailable_, fault.isEmpty() ? "quiet" : "attention");
    sendAvailable_->setText(!fault.isEmpty() ? fault : "Available to send: " +
        (available_ > 0 || property("pgn_wallet_balance_known").toBool() ? pgn::wallet::formatAtomicPgn(available_) : QString("—")) + " " + unit_);
    const bool recipientGood = wallet::checkAddress(recipient, testnet_).valid();
    const auto name = recipientGood ? book_.nameOf(recipient) : QString{};
    toFact_->setText(!recipientGood ? QString("—") : (name.isEmpty() ? QString{} : "<span style=\"font:600 13px 'Segoe UI'\">" + name.toHtmlEscaped() + "</span><br>") + walletAddressHtml(recipient));
    amountFact_->setText(amountGood ? pgn::wallet::formatAtomicPgn(*number) + " " + unit_ : QString("—"));
    leftFact_->setText(amountGood ? pgn::wallet::formatAtomicPgn(available_ - *number) + " " + unit_ + ", less the fee" : QString("—"));
    send_->setEnabled(recipientGood && amountGood && !sending_);
}
void WalletAccountPanel::showSendMessage(const QString& text, const char* role)
{
    setWalletRole(sendMessage_, role);
    showHint(sendMessage_, text.left(600));
    const bool sent = !sentTransaction_.isEmpty();
    copySent_->setVisible(sent);
    seeSent_->setVisible(sent);
    nameSent_->setVisible(sent && !sentTo_.isEmpty() && !book_.find(sentTo_));
}
// Written before the payment leaves: whatever happens next, Horizon knows whom it was for.
qint64 WalletAccountPanel::keepPayment(const QString& recipient, qint64 amount, std::optional<qint64> fee)
{
    return journal_.begin({0, {}, walletKey(), QDateTime::currentDateTime(), fee, {}, {{recipient, amount}}});
}
void WalletAccountPanel::paymentFailed(const QString& error, bool mayHaveLeft, qint64 kept)
{
    sending_ = false;
    sentTransaction_.clear();
    if (!mayHaveLeft) journal_.drop(kept);
    else historyRead_.clear(); // the history is read again at once: it knows
    // The history may have answered before the wallet did.
    const bool left = mayHaveLeft && kept && std::ranges::none_of(journal_.unanswered(walletKey()), [kept](const auto& one) { return one.id == kept; });
    if (left) showSendMessage("The wallet's answer was lost, but the payment did leave: it is in History. Don't send it again.", "note-good");
    else showSendMessage(error + (mayHaveLeft ? " The payment may still have left: look in History before you try again." : ""), "note");
    presentPeople();
    checkPayment();
    refreshWallet();
}
// An answer for a wallet that is no longer on screen: only the journal learns it.
void WalletAccountPanel::answerOfFormer(const QString& txid, const QString& error, qint64 kept)
{
    if (error.isEmpty()) journal_.settle(kept, txid);
    else if (neverLeft(error)) journal_.drop(kept);
}
// The refusals after which nothing can have left. Every other failure is an answer that did not arrive.
bool WalletAccountPanel::neverLeft(const QString& error)
{
    return error.startsWith("Core RPC error") // Core's own words
        || error == "Core RPC cookie is not ready" || error == "Verified loaded display wallet required" || error.startsWith("Wait for the "); // Horizon did not ask
}
// "12.5 tPGN, today 14:20": the latest payment to this address that had no answer, from any wallet.
QString WalletAccountPanel::waitingPayment(const QString& recipient) const
{
    const auto script = wallet::checkAddress(recipient, testnet_).script;
    const auto waiting = journal_.unansweredTo(script);
    if (waiting.isEmpty()) return {};
    qint64 amount = 0;
    for (const auto& output : waiting.first().outputs) if (wallet::checkAddress(output.address, testnet_).script == script) amount += output.amount;
    return wallet::formatAtomicPgn(amount, true) + " " + unit_ + ", " + walletWhen(waiting.first().at.toSecsSinceEpoch()).toLower();
}
// The wallet's history tells whether a payment without an answer left.
void WalletAccountPanel::matchLostPayments()
{
    QList<wallet::PaymentJournal::Seen> seen;
    for (const auto& entry : entries_) if (entry.value("category") == "send")
        seen.append({entry.value("txid").toString(), entry.value("address").toString(), pgn::wallet::exactAtomicField(entry, "amount").value_or(0), walletHistoryTime(entry)});
    if (!journal_.reconcile(walletKey(), seen)) return;
    if (sentTransaction_.isEmpty() && !sending_) showSendMessage("The payment that had no answer did leave: it is in History.", "note-good");
    presentPeople();
    checkPayment();
}
void WalletAccountPanel::paymentSent(const QString& txid, qint64 kept, const QString& recipient)
{
    sending_ = false;
    journal_.settle(kept, txid);
    sentTransaction_ = txid;
    sentTo_ = recipient; // the address that was paid, whatever the field holds by now
    const auto name = book_.nameOf(sentTo_);
    if (recipient_->text().trimmed() == recipient) {
        recipient_->clear();
        amount_->clear();
    }
    showSendMessage("Payment sent" + (name.isEmpty() ? QString{} : " to " + name) + ". Transaction " + txid, "note-good");
    presentPeople();
    checkPayment();
    historyRead_.clear();
    refreshWallet();
}
void WalletAccountPanel::presentPeople()
{
    people_->present(walletKey());
    contactsPage_->present();
}
QStringList WalletAccountPanel::unnamedPayees() const
{
    QStringList found;
    const auto offer = [&](const QString& address) {
        if (!address.isEmpty() && !found.contains(address) && !book_.find(address)) found.append(address);
    };
    for (const auto& payment : journal_.payments(walletKey(), 50)) for (const auto& output : payment.outputs) offer(output.address);
    // Payments made before Horizon kept them, or from the console: PGN Core still knows whom they were for.
    for (const auto& entry : entries_) if (entry.value("category") == "send") offer(entry.value("address").toString());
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
        showHint(weak->account_, error);
        if (error.isEmpty()) weak->locked_ = false;
        weak->refreshWallet();
    });
    secret.fill(QChar(0));
}
void WalletAccountPanel::openReview(const QString& recipient, qint64 amount, std::optional<qint64> fee, bool estimate, std::function<void()> send)
{
    const auto provider = providerGeneration_;
    WalletPaymentReview::Payment payment{walletTitle(), recipient, unit_, amount, fee, estimate, {}, {}, {}, {}};
    if (const auto* contact = book_.find(recipient)) {
        payment.name = contact->name;
        payment.badge = contactBadge(contact->name, contact->color, 26);
    } else payment.twin = book_.likeness(recipient).of;
    payment.waiting = waitingPayment(recipient);
    payment.firstTime = !journal_.paid(wallet::checkAddress(recipient, testnet_).script).times;
    auto* review = new WalletPaymentReview(payment, this);
    review->setAttribute(Qt::WA_DeleteOnClose);
    review_ = review;
    connect(review, &QDialog::finished, this, [this, provider, send = std::move(send)](int result) {
        if (providerGeneration_ != provider) return; // another wallet is on screen: nothing leaves
        if (result == QDialog::Accepted) { send(); return; }
        sending_ = false;
        checkPayment();
    });
    review->open();
}
void WalletAccountPanel::reviewPayment()
{
    book_.refresh(); // the names of the review are those of now
    resolveRecipient();
    const auto recipient = recipient_->text().trimmed();
    const auto number = pgn::wallet::parsePgnTransfer(amount_->text().trimmed());
    if (sending_ || recipient.isEmpty() || !number || *number <= 0 || *number > available_) return checkPayment();
    if (locked_ && !light_) {
        openWithPassphrase();
        return;
    }
    sending_ = true;
    sentTransaction_.clear();
    showSendMessage({}, "note");
    checkPayment();
    const QPointer<WalletAccountPanel> weak(this);
    const auto provider = providerGeneration_;
    const auto amount = *number;
    if (light_) {
        const auto atomicAmount = QString::number(amount);
        request_("quotePayment", {recipient, atomicAmount}, [weak, provider, recipient, amount, atomicAmount](QJsonValue value, QString error) {
            if (!weak || weak->providerGeneration_ != provider) return;
            if (!error.isEmpty()) return weak->paymentFailed(error, false);
            const auto quote = value.toObject();
            bool valid = false;
            const auto fee = quote.value("fee_atomic").toString().toLongLong(&valid);
            if (!valid || fee < 0 || quote.value("recipient") != recipient || quote.value("amount_atomic") != atomicAmount)
                return weak->paymentFailed("The wallet returned an invalid fee quote.", false);
            weak->openReview(recipient, amount, fee, false, [weak, provider, quote, recipient, amount, fee] {
                const auto kept = weak->keepPayment(recipient, amount, fee);
                weak->request_("commitPayment", {quote}, [weak, provider, kept, recipient](QJsonValue result, QString failure) {
                    if (!weak) return;
                    // A payment the wallet has signed and saved says so itself: "Payment saved. Retry…". A wallet program
                    // that stopped, or lost its node, may have signed and sent before: only its other answers are refusals.
                    const bool saved = failure.startsWith("Payment saved");
                    const bool unsure = failure == "The wallet operation was interrupted." || failure == "The protected wallet or configured Full Node is unavailable.";
                    // The answer is kept even when another wallet is on screen by now.
                    if (weak->providerGeneration_ != provider) {
                        if (failure.isEmpty()) weak->journal_.settle(kept, result.toString());
                        else if (!saved && !unsure) weak->journal_.drop(kept);
                        return;
                    }
                    if (!failure.isEmpty()) return weak->paymentFailed(failure, unsure, saved ? 0 : kept);
                    weak->paymentSent(result.toString(), kept, recipient);
                });
            });
        });
        return;
    }
    // The canonical text of the amount goes to Core and is what the review shows.
    const auto exact = pgn::wallet::formatAtomicPgn(amount);
    request_("validateaddress", {recipient}, [weak, provider, recipient, amount, exact](QJsonValue value, QString error) {
        if (!weak || weak->providerGeneration_ != provider) return;
        if (!error.isEmpty()) return weak->paymentFailed(error, false);
        if (!value.toObject().value("isvalid").toBool()) return weak->paymentFailed("PGN Core rejected this " + weak->unit_ + " address.", false);
        // Core prepares the payment without signing or sending it, only to tell its fee. The fee of the payment itself
        // can differ slightly when Core picks other coins, so the review says "About".
        weak->request_("walletcreatefundedpsbt", {QJsonArray{}, QJsonArray{QJsonObject{{recipient, exact}}}, 0, QJsonObject{}, false},
            [weak, provider, recipient, amount, exact](QJsonValue plan, QString refusal) {
            if (!weak || weak->providerGeneration_ != provider) return;
            const auto fee = refusal.isEmpty() ? pgn::wallet::exactAtomicField(plan.toObject(), "fee") : std::nullopt;
            if (!refusal.isEmpty() && !refusal.contains("Method not found", Qt::CaseInsensitive))
                return weak->paymentFailed(refusal.contains("Insufficient funds", Qt::CaseInsensitive)
                    ? QString("The available balance doesn't cover this amount and its network fee. Send a little less.") : refusal, false);
            weak->openReview(recipient, amount, fee && *fee >= 0 ? fee : std::nullopt, true, [weak, provider, recipient, amount, exact, fee] {
                const auto kept = weak->keepPayment(recipient, amount, fee);
                weak->request_("sendtoaddress", {recipient, exact}, [weak, provider, kept, recipient](QJsonValue result, QString failure) {
                    if (!weak) return;
                    if (weak->providerGeneration_ != provider) return weak->answerOfFormer(result.toString(), failure, kept);
                    if (!failure.isEmpty()) return weak->paymentFailed(failure, !neverLeft(failure), kept);
                    weak->paymentSent(result.toString(), kept, recipient);
                });
            });
        });
    });
}

// ---- Receive -----------------------------------------------------------------------------------------------------
QWidget* WalletAccountPanel::receivePage()
{
    auto* page = receivePage_ = new QWidget;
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
    address_ = walletLabel({});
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
    actions->addStretch();
    box->addLayout(actions);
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
    addressesEmpty_ = emptyState("pgn-wallet-addresses-empty");
    listBox->addWidget(addressesEmpty_);
    addresses_ = walletTable({"Label", "Address", "State", "Received · " + unit_}, {3});
    addresses_->setObjectName("pgn-wallet-addresses");
    addresses_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    listBox->addWidget(addresses_, 1);
    row->addWidget(list, 13);

    bindWalletCopy(copyAddress_, [this] { return shownAddress_; });
    connect(addresses_, &QTableWidget::currentCellChanged, this, [this](int at) {
        if (at < 0 || !addresses_->item(at, 1) || !addresses_->item(at, 2)) return;
        showAddress(addresses_->item(at, 1)->text(), addresses_->item(at, 0)->data(Qt::UserRole).toString(), addresses_->item(at, 2)->text());
    });
    connect(generate_, &QPushButton::clicked, this, [this] {
        generate_->setEnabled(false);
        const auto provider = providerGeneration_;
        const auto label = label_->text().trimmed();
        const QPointer<WalletAccountPanel> weak(this);
        request_("getnewaddress", {label, "bech32"}, [weak, provider, label](QJsonValue value, QString error) {
            if (!weak || weak->providerGeneration_ != provider) return;
            weak->generate_->setEnabled(true);
            if (error.isEmpty() && (!value.isString() || value.toString().isEmpty())) error = "The wallet did not return an address.";
            if (!error.isEmpty()) {
                setWalletRole(weak->addressState_, "attention");
                weak->addressState_->setText("No address was created. " + error.left(400));
                return;
            }
            weak->label_->clear();
            weak->showAddress(value.toString(), label, "Not used yet");
            weak->refreshWallet();
        });
    });
    connect(label_, &QLineEdit::returnPressed, generate_, &QPushButton::click);
    return page;
}
void WalletAccountPanel::showAddress(const QString& address, const QString& label, const QString& state)
{
    shownAddress_ = address;
    address_->setText(address.isEmpty() ? QString("—") : walletAddressHtml(address));
    setWalletRole(addressState_, "quiet");
    addressState_->setText(address.isEmpty() ? QString("Create an address to be paid.")
        : light_ ? QString("This wallet has one address: your mining rewards and payments arrive on it.")
                 : (label.isEmpty() ? QString() : label + " · ") + state);
    copyAddress_->setEnabled(!address.isEmpty());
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
    showHint(addressesEmpty_, rows.isEmpty() ? QString(light_ ? "This wallet has no address yet. Set it up to be paid."
                                                              : "No receiving address yet. Create one to be paid.") : QString{});
    const QSignalBlocker quiet(addresses_);
    addresses_->setRowCount(rows.size());
    addresses_->setColumnHidden(3, light_); // the Mining wallet gives no sum per address; History has every payment
    int chosen = -1, proposed = -1;
    for (int at = 0; at < rows.size(); ++at) {
        const auto row = rows[at].toObject();
        const auto amount = pgn::wallet::exactAtomicField(row, "amount");
        const auto label = row.value("label").toString(), address = row.value("address").toString();
        const bool used = light_ || (amount && *amount > 0) || !row.value("txids").toArray().isEmpty();
        const QStringList cells{label.isEmpty() ? QString("—") : label, address, used ? "Used" : "Not used yet",
                                amount ? pgn::wallet::formatAtomicPgn(*amount) : QString("—")};
        for (int column = 0; column < cells.size(); ++column) {
            auto* item = addresses_->item(at, column);
            if (!item) addresses_->setItem(at, column, item = new QTableWidgetItem);
            if (item->text() != cells[column]) item->setText(cells[column]);
            item->setToolTip(cells[column]);
            if (column == 0) item->setData(Qt::UserRole, label);
            if (column == 2) item->setForeground(used ? QColor("#9fc4c4") : QColor("#69efc5"));
            if (column == 3) item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        }
        if (address == shownAddress_) chosen = at;
        if (proposed < 0 && !internalLabel(label) && (light_ || !used)) proposed = at;
    }
    if (chosen < 0 && shownAddress_.isEmpty()) chosen = proposed;
    if (chosen >= 0) {
        addresses_->selectRow(chosen);
        showAddress(addresses_->item(chosen, 1)->text(), addresses_->item(chosen, 0)->data(Qt::UserRole).toString(), addresses_->item(chosen, 2)->text());
    } else if (shownAddress_.isEmpty() && !rows.isEmpty()) {
        addresses_->clearSelection();
        addressState_->setText("Every address here has been used. Create a new one, or choose one in the list.");
    }
}
void WalletAccountPanel::showReceivingSetup()
{
    tabs_->setCurrentWidget(receivePage_);
    (newAddress_->isHidden() ? static_cast<QWidget*>(copyAddress_) : generate_)->setFocus(Qt::OtherFocusReason);
}

// ---- History -----------------------------------------------------------------------------------------------------
QWidget* WalletAccountPanel::historyPage()
{
    auto* page = historyPage_ = new QWidget;
    auto* box = new QVBoxLayout(page);
    box->setContentsMargins(0, 10, 0, 4);
    box->setSpacing(8);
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
    tools->addStretch();
    search_ = new QLineEdit;
    search_->setObjectName("pgn-wallet-history-search");
    search_->setPlaceholderText("Search an address, label, amount or transaction");
    search_->setAccessibleName("Search the history");
    search_->setClearButtonEnabled(true);
    search_->setMaximumWidth(340);
    search_->setMinimumWidth(240);
    tools->addWidget(search_, 1);
    box->addLayout(tools);
    historyEmpty_ = emptyState("pgn-wallet-history-empty");
    box->addWidget(historyEmpty_);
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
    foot->addWidget(historyStatus_, 1);
    older_ = new QPushButton("Show older entries");
    older_->setObjectName("pgn-wallet-history-older");
    older_->hide();
    foot->addWidget(older_);
    box->addLayout(foot);

    connect(kinds_, &QButtonGroup::idClicked, this, [this](int) { presentHistoryFilter(); });
    connect(search_, &QLineEdit::textChanged, this, [this] { presentHistoryFilter(); });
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
        // The entries already read stay: only the next page is asked.
        const int skip = historyWanted_;
        historyWanted_ += HistoryPage;
        older_->setEnabled(false);
        ++pending_;
        readHistory(refreshGeneration_, skip, entries_);
    });
    presentEntry();
    return page;
}
void WalletAccountPanel::readHistory(quint64 generation, int skip, std::vector<QJsonObject> entries)
{
    const QPointer<WalletAccountPanel> weak(this);
    request_("listtransactions", walletHistoryParameters(skip, HistoryPage),
        [weak, generation, skip, entries = std::move(entries)](QJsonValue value, QString error) mutable {
        if (!weak || weak->refreshGeneration_ != generation) return;
        if (!error.isEmpty()) {
            --weak->pending_;
            weak->older_->setEnabled(true);
            weak->historyStatus_->setText("History could not refresh: " + error);
            if (weak->entries_.empty()) { showHint(weak->historyEmpty_, error); showHint(weak->latestEmpty_, error); }
            return;
        }
        const auto page = value.toArray();
        bool good = value.isArray();
        QSet<QString> known;
        const auto identity = [](const QJsonObject& row) { return walletHistoryOutput(row) + ":" + row.value("category").toString(); };
        // A payment that arrives between two pages moves the older ones down: a repeated entry is kept once.
        if (skip) for (const auto& row : entries) known.insert(identity(row));
        for (const auto& entry : page) {
            if (!entry.isObject()) { good = false; break; }
            const auto row = entry.toObject();
            if (!skip || !known.contains(identity(row))) entries.push_back(row);
        }
        if (!good) {
            --weak->pending_;
            weak->older_->setEnabled(true);
            weak->historyStatus_->setText("History response is invalid; the last verified entries are retained.");
            return;
        }
        // The Mining wallet answers with everything it has read; Core answers page by page.
        const bool full = !weak->light_ && page.size() >= HistoryPage;
        if (full && skip + HistoryPage < weak->historyWanted_) {
            weak->readHistory(generation, skip + HistoryPage, std::move(entries));
            return;
        }
        --weak->pending_;
        weak->older_->setEnabled(true);
        weak->historyRead_ = weak->historyKey_;
        // A payment that lost its answer may be among them, new or not.
        const auto former = std::exchange(weak->entries_, std::move(entries));
        weak->matchLostPayments();
        // The same entries again (the Mining wallet is read every five seconds): a long table is not filled anew.
        if (weak->historyShown_ && weak->historyMore_ == full && weak->entries_ == former) return;
        weak->historyMore_ = full;
        weak->historyShown_ = true;
        weak->presentHistory();
    });
}
// The Mining wallet's history says how much left, not to whom: Horizon kept it when it sent the payment.
QJsonObject WalletAccountPanel::withPayee(QJsonObject entry) const
{
    if (entry.value("category") != "send" || !entry.value("address").toString().isEmpty()) return entry;
    if (const auto payment = journal_.payment(entry.value("txid").toString())) entry.insert("address", payment->outputs.first().address);
    return entry;
}
void WalletAccountPanel::presentHistory()
{
    QJsonArray rows;
    for (const auto& entry : entries_) rows.append(withPayee(entry));
    presentWalletHistory(transactions_, rows, [this](const QString& address) { return book_.nameOf(address); });
    setProperty("pgn_wallet_history_rows", rows.size());
    const int count = transactions_->rowCount();
    for (int i = 0; i < int(latestRows_.size()); ++i) {
        auto& line = latestRows_[size_t(i)];
        const bool there = i < count;
        for (auto* label : {line.type, line.when, line.amount}) label->setVisible(there);
        if (!there) continue;
        const auto entry = transactions_->item(i, 0)->data(HistoryEntry).toJsonObject();
        line.type->setText(transactions_->item(i, 1)->text());
        line.when->setText(walletWhen(walletHistoryTime(entry)));
        line.amount->setText(transactions_->item(i, 3)->text());
        line.amount->setToolTip(walletEntryState(entry));
        const auto style = walletMonoStyle(13, walletEntryColor(entry).name());
        if (line.amount->styleSheet() != style) line.amount->setStyleSheet(style);
    }
    showHint(latestEmpty_, count ? QString{} : QString("Payments and mining rewards are listed here."));
    showHint(historyEmpty_, count ? QString{} : QString("No transactions yet. Payments you receive or send are listed here."));
    older_->setVisible(historyMore_);
    if (count && transactions_->currentRow() < 0) transactions_->selectRow(0);
    presentHistoryFilter();
}
void WalletAccountPanel::presentHistoryFilter()
{
    const int kind = kinds_->checkedId();
    const auto text = search_->text().trimmed().toLower();
    int shown = 0, first = -1;
    for (int i = 0; i < transactions_->rowCount(); ++i) {
        const auto* item = transactions_->item(i, 0);
        const bool match = (kind == 0 || item->data(HistoryKind).toInt() == kind) &&
                           (text.isEmpty() || item->data(HistorySearch).toString().contains(text));
        transactions_->setRowHidden(i, !match);
        shown += match;
        if (match && first < 0) first = i;
    }
    const int count = transactions_->rowCount();
    if (first >= 0 && (transactions_->currentRow() < 0 || transactions_->isRowHidden(transactions_->currentRow()))) transactions_->selectRow(first);
    const bool filtered = kind != 0 || !text.isEmpty();
    if (count) {
        showHint(historyEmpty_, shown ? QString{} : QString(historyMore_
            ? "Nothing matches among the entries read so far. Show older entries, or clear the search." : "Nothing matches. Clear the search or choose All."));
        historyStatus_->setText((filtered ? QString("%1 of %2 entries").arg(shown).arg(count) : count == 1 ? QString("1 entry") : QString("%1 entries").arg(count)) +
            (historyMore_ ? " read so far" : "") + " · newest first · dates in local time");
    }
    presentEntry();
}
void WalletAccountPanel::presentEntry()
{
    const int row = transactions_->currentRow();
    const auto* item = row < 0 || transactions_->isRowHidden(row) ? nullptr : transactions_->item(row, 0);
    const auto entry = item ? item->data(HistoryEntry).toJsonObject() : QJsonObject{};
    const bool there = !entry.isEmpty();
    entryType_->setText(there ? transactions_->item(row, 1)->text() : QString("Choose an entry"));
    entryAmount_->setVisible(there);
    entryFacts_->setVisible(there);
    // A name goes with an address somebody else owns: the one this wallet paid.
    const auto payee = entry.value("category") == "send" ? entry.value("address").toString() : QString{};
    const auto* contact = book_.find(payee);
    entryName_->setVisible(there && contact);
    if (contact) entryName_->setText(QString("To <b>%1</b>").arg(contact->name.toHtmlEscaped()));
    nameEntry_->setVisible(there && !contact && wallet::checkAddress(payee, testnet_).valid());
    copyTransaction_->setVisible(there);
    const auto hash = entry.value("blockhash").toString();
    showBlock_->setVisible(there && onShowBlock && !hash.isEmpty());
    if (!there) return;
    entryAmount_->setText(transactions_->item(row, 3)->text() + " " + unit_);
    const auto style = walletMonoStyle(18, walletEntryColor(entry).name());
    if (entryAmount_->styleSheet() != style) entryAmount_->setStyleSheet(style);
    const auto confirmations = entry.value("confirmations").toInteger();
    entryFacts_->present(entryState_, entry.value("category") == "immature"
        ? QString("%1 of %2 confirmations: it can be spent in %3 blocks").arg(confirmations).arg(WalletRewardConfirmations).arg(WalletRewardConfirmations - confirmations)
        : confirmations > 0 ? (confirmations == 1 ? QString("1 confirmation") : QString("%1 confirmations").arg(confirmations)) : walletEntryState(entry));
    const auto when = walletHistoryTime(entry);
    entryFacts_->present(entryDate_, when ? walletWhen(when) : QString{});
    entryFacts_->present(entryUtc_, when ? QDateTime::fromSecsSinceEpoch(when).toUTC().toString("yyyy-MM-dd HH:mm:ss") : QString{});
    entryFacts_->present(entryLabel_, entry.value("label").toString());
    entryFacts_->present(entryAddress_, walletAddressHtml(entry.value("address").toString()));
    const auto fee = pgn::wallet::exactAtomicField(entry, "fee");
    entryFacts_->present(entryFee_, fee ? pgn::wallet::formatAtomicPgn(*fee < 0 ? -*fee : *fee) : QString{});
    const auto height = entry.value("blockheight");
    entryFacts_->present(entryBlock_, height.isDouble() ? QString::number(height.toInteger()) : QString{});
    entryFacts_->present(entryId_, walletAddressHtml(entry.value("txid").toString()));
}

// ---- The wallet on screen ----------------------------------------------------------------------------------------
void WalletAccountPanel::setMiningWalletPresent(bool present) { miningPresent_ = present; presentIdentity(); }
void WalletAccountPanel::presentIdentity()
{
    title_->setText(walletTitle());
    fromFact_->setText(walletTitle());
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
    count_->hide();
    protection_->hide();
    label_->setVisible(!light_);
    pendingCaption_->setVisible(!light_);
    balances_[1]->setVisible(!light_);
    confirmedOnly_->setVisible(light_);
    generate_->setText(light_ ? "Set up receiving address" : "Create");
    generate_->setEnabled(true);
    retry_->hide();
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
    if (review_) review_->reject(); // a review belongs to the wallet it was opened for
    pending_ = 0;
    available_ = 0;
    sending_ = locked_ = historyMore_ = historyShown_ = false;
    walletName_.clear();
    historyKey_.clear();
    historyRead_.clear();
    historyWanted_ = HistoryPage;
    entries_.clear();
    sentTransaction_.clear();
    setProperty("pgn_wallet_account_observed", false);
    setProperty("pgn_wallet_balance_known", false);
    setProperty("pgn_wallet_protected_address_fingerprint", QVariant{});
    updateProviderControls();
    label_->clear();
    recipient_->clear();
    amount_->clear();
    sentTo_.clear();
    presentPeople();
    search_->clear();
    kinds_->button(0)->setChecked(true);
    showSendMessage({}, "note");
    addresses_->setRowCount(0);
    transactions_->setRowCount(0);
    showAddress({}, {}, {});
    addressState_->clear();
    for (auto* balance : balances_) balance->setText("— " + unit_);
    for (const auto& line : latestRows_) for (auto* text : {line.type, line.when, line.amount}) text->hide();
    checkPayment();
    presentEntry();
    showHint(balanceHint_, "Reading the selected wallet…");
    for (auto* label : {addressesEmpty_, historyEmpty_, latestEmpty_}) showHint(label, Reading);
    showHint(account_, "Reading the selected wallet…");
    refreshWallet();
}
void WalletAccountPanel::presentInfo(const QJsonObject& data)
{
    const bool encrypted = data.contains("unlocked_until");
    locked_ = encrypted && data.value("unlocked_until").toInteger() == 0;
    const bool watching = data.contains("private_keys_enabled") && !data.value("private_keys_enabled").toBool();
    const auto before = walletKey();
    walletName_ = light_ ? QString{} : data.value("walletname").toString();
    if (walletKey() != before || !property("pgn_wallet_account_observed").toBool()) presentPeople();
    showHint(account_, data.value("account_status").toString()); // the Mining wallet says what it is doing
    if (!light_) {
        protection_->setText(watching ? "Read only" : locked_ ? "Locked" : encrypted ? "Unlocked" : "Not encrypted");
        setWalletRole(protection_, watching || locked_ ? "chip" : "chip-attention");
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
    setProperty("pgn_wallet_account_observed", true);
    retry_->setVisible(data.value("payment_pending").toBool());
    presentIdentity();
}
void WalletAccountPanel::presentBalances(const QJsonObject& mine)
{
    const QStringList keys{"trusted", "untrusted_pending", "immature"};
    bool complete = true;
    for (int i = 0; i < 3; ++i) {
        const auto amount = pgn::wallet::exactAtomicField(mine, keys[i]);
        // The Mining wallet reads confirmed blocks only: it has no pending sum, and that is not a fault.
        if (!(light_ && i == 1)) complete &= amount && *amount >= 0;
        balances_[i]->setText(!amount ? "— " + unit_ : i == 0 ? walletAmountHtml(*amount, unit_, WalletBalancePx, 28)
                                                              : pgn::wallet::formatAtomicPgn(*amount) + " " + unit_);
        if (i == 0) balances_[0]->setAccessibleName(amount ? "Available " + pgn::wallet::formatAtomicPgn(*amount) + " " + unit_ : QString("Available: unknown"));
        // Money on its way is the one figure worth a warning colour.
        if (i == 1) {
            const auto style = WalletFigureStyle(amount && *amount > 0);
            if (balances_[i]->styleSheet() != style) balances_[i]->setStyleSheet(style);
        }
    }
    // Alex 13 Dec 2026: no "Nothing received yet" line. Without an address yet, the status line says what to do.
    showHint(balanceHint_, complete || light_ ? QString{} : QString("The node did not give exact balances. Nothing is shown rather than a guess."));
    available_ = complete || light_ ? pgn::wallet::exactAtomicField(mine, "trusted").value_or(0) : 0;
    setProperty("pgn_wallet_balance_known", complete);
    if (!complete && !light_) showHint(account_, "Exact native wallet balances are unavailable");
    checkPayment();
}
void WalletAccountPanel::refreshWallet()
{
    if (pending_) return;
    if (!ready_()) {
        // Nothing can be read: say so instead of leaving bare dashes.
        if (!property("pgn_wallet_account_observed").toBool())
            showHint(balanceHint_, "Waiting for the node. Your balance appears here as soon as it answers.");
        return;
    }
    pending_ = 4;
    const auto generation = ++refreshGeneration_;
    const QPointer<WalletAccountPanel> weak(this);
    const auto current = [weak, generation] { return weak && weak->refreshGeneration_ == generation; };
    const auto unreadable = [weak](const QString& error) {
        showHint(weak->account_, error);
        weak->available_ = 0;
        weak->setProperty("pgn_wallet_balance_known", false);
        weak->checkPayment();
    };
    request_("getwalletinfo", {}, [weak, current, unreadable, generation](QJsonValue value, QString error) {
        if (!current()) return;
        --weak->pending_;
        if (error.isEmpty()) weak->presentInfo(value.toObject());
        else unreadable(error);
        if (weak->light_) return;
        // Core's list is read again only when a transaction or a block changed it, or when the user asks.
        if (!error.isEmpty() || (!weak->historyKey_.isEmpty() && weak->historyKey_ == weak->historyRead_)) { --weak->pending_; return; }
        weak->readHistory(generation, 0, {});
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
    if (light_) readHistory(generation, 0, {});
    request_("listreceivedbyaddress", {0, true}, [weak, current](QJsonValue value, QString error) {
        if (!current()) return;
        --weak->pending_;
        if (error.isEmpty()) weak->presentAddresses(value.toArray());
    });
}
void WalletAccountPanel::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    // On a narrow window the sum and the list keep the room; the same entries stay in History.
    latest_->setVisible(width() >= 1000);
    entry_->setVisible(width() >= 1000);
}
}
