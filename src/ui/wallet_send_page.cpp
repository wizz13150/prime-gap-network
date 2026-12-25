#include "ui/date_text.h"
#include "ui/wallet_send_page.h"
#include "wallet/currency_units.h"
#include "wallet/payment_link.h"
#include <pgn/exact_amount.h>
#include <QBoxLayout>
#include <QDir>
#include <QInputDialog>
#include <QRegularExpression>
#include <QScopedValueRollback>
#include <QScrollArea>
#include <QShortcut>
#include <cmath>

namespace pgn::ui {
using wallet::formatAtomicPgn;
using wallet::JournalPayment;
using wallet::PaymentAsk;
using wallet::PaymentOutput;
using wallet::PaymentPlan;
namespace {
constexpr int MostRecipients = 20, WideRow = 620;
enum FeeChoice { FeeAutomatic, FeeLowest, FeeCustom };
QPushButton* link(const QString& text, const char* object)
{
    auto* button = new QPushButton(text);
    button->setObjectName(object);
    button->setProperty("walletRole", "link");
    button->setCursor(Qt::PointingHandCursor);
    return button;
}
}
QString paymentProof(const JournalPayment& payment, const QString& unit)
{
    QStringList lines{"Payment sent on " + utcDateText(payment.at.toSecsSinceEpoch())};
    for (const auto& output : payment.outputs) lines.append(formatAtomicPgn(output.amount, true) + " " + unit + " to " + output.address);
    lines.append("Transaction " + payment.txid);
    return lines.join('\n');
}

WalletSendPage::WalletSendPage(wallet::AddressBook& book, wallet::PaymentJournal& journal, const QString& unit, bool testnet, QWidget* parent)
    : QWidget(parent), book_(book), journal_(journal), unit_(unit), testnet_(testnet)
{
    setObjectName("pgn-wallet-send-page");
    auto* whole = new QVBoxLayout(this);
    whole->setContentsMargins(0, 12, 0, 4);
    whole->setSpacing(12);
    lostNotice_ = new WalletNotice;
    lostNotice_->setObjectName("pgn-wallet-lost-notice");
    lostNotice_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum); // a line, even when the page has room to give
    whole->addWidget(lostNotice_);
    auto* top = new QHBoxLayout;
    top->setSpacing(12);
    form_ = walletCard();
    auto* box = new QVBoxLayout(form_);
    box->setContentsMargins(18, 12, 18, 14);
    box->setSpacing(6);
    auto* head = new QHBoxLayout;
    head->addWidget(walletLabel("Send to", "title"), 1);
    availableText_ = walletLabel({}, "quiet");
    availableText_->setObjectName("pgn-wallet-send-available");
    availableText_->setWordWrap(false);
    head->addWidget(availableText_);
    box->addLayout(head);
    auto* rows = new QWidget;
    rows->setProperty("walletPlain", true);
    rowsBox_ = new QVBoxLayout(rows);
    rowsBox_->setContentsMargins(0, 0, 0, 0);
    rowsBox_->setSpacing(4);
    scroll_ = new QScrollArea;
    scroll_->setObjectName("pgn-wallet-send-rows");
    scroll_->setFrameShape(QFrame::NoFrame);
    scroll_->setStyleSheet("QScrollArea{background:transparent;border:0;}");
    scroll_->setWidgetResizable(true);
    scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll_->setWidget(rows);
    scroll_->setFocusPolicy(Qt::NoFocus);
    box->addWidget(scroll_);
    add_ = link("+ Add a recipient", "pgn-wallet-add-recipient");
    add_->setToolTip("Pay several people in one payment, with one fee.");
    box->addWidget(add_, 0, Qt::AlignLeft);
    auto* noteLine = new QHBoxLayout;
    noteLine->setSpacing(10);
    auto* noteCaption = walletLabel("Note");
    noteCaption->setFixedWidth(42);
    noteLine->addWidget(noteCaption);
    note_ = new QLineEdit;
    note_->setObjectName("pgn-wallet-send-note");
    note_->setPlaceholderText("What it is for. Only you see it, on this computer.");
    note_->setMaxLength(wallet::PaymentJournal::NoteLength);
    note_->setAccessibleName("Private note");
    noteCaption->setBuddy(note_);
    noteLine->addWidget(note_, 1);
    box->addLayout(noteLine);
    feeRow_ = new QWidget;
    feeRow_->setProperty("walletPlain", true);
    auto* feeLine = new QHBoxLayout(feeRow_);
    feeLine->setContentsMargins(0, 0, 0, 0);
    feeLine->setSpacing(6);
    auto* feeCaption = walletLabel("Fee");
    feeCaption->setFixedWidth(46);
    feeLine->addWidget(feeCaption);
    fees_ = new QButtonGroup(this);
    const std::pair<const char*, const char*> choices[]{{"Automatic", "PGN Core chooses the fee from the payments it sees waiting."},
                                                        {"Lowest", "The least that nodes accept to pass on. Enough while few payments are waiting."},
                                                        {"Custom", "Your own fee, in coins for 1,000 bytes. An ordinary payment takes about 140 bytes."}};
    for (int i = 0; i < 3; ++i) {
        auto* chip = new QPushButton(choices[i].first);
        chip->setCheckable(true);
        chip->setObjectName(QString("pgn-wallet-fee-%1").arg(i));
        chip->setProperty("walletRole", "choice");
        chip->setToolTip(choices[i].second);
        chip->setCursor(Qt::PointingHandCursor);
        fees_->addButton(chip, i);
        feeLine->addWidget(chip);
    }
    fees_->button(FeeAutomatic)->setChecked(true);
    fee_ = new QLineEdit;
    fee_->setObjectName("pgn-wallet-fee-rate");
    fee_->setPlaceholderText(unit_ + " for 1,000 bytes");
    fee_->setAccessibleName("Fee in " + unit_ + " for 1,000 bytes");
    fee_->setMaximumWidth(190);
    fee_->hide();
    feeLine->addWidget(fee_);
    feeState_ = walletLabel({}, "quiet");
    feeState_->setObjectName("pgn-wallet-fee-state");
    feeLine->addWidget(feeState_, 1);
    choose_ = link("Choose coins\u2026", "pgn-wallet-choose-coins");
    choose_->setToolTip("Pick by hand the coins that pay. PGN Core chooses well by itself.");
    connect(choose_, &QPushButton::clicked, this, [this] { chooseCoins(); });
    feeLine->addWidget(choose_);
    box->addWidget(feeRow_);
    box->addSpacing(4);
    auto* actions = new QHBoxLayout;
    actions->setSpacing(12);
    send_ = new WalletSendButton("Review payment…");
    send_->setObjectName("pgn-wallet-review-payment");
    send_->setEnabled(false);
    send_->setProperty("pgn_primary", true);
    actions->addWidget(send_);
    retry_ = new QPushButton("Retry saved payment");
    retry_->setObjectName("pgn-wallet-retry");
    retry_->hide();
    actions->addWidget(retry_);
    safe_ = walletLabel({});
    actions->addWidget(safe_, 1);
    box->addLayout(actions);
    message_ = walletLabel({}, "note");
    message_->setObjectName("pgn-wallet-send-message");
    message_->setTextFormat(Qt::PlainText);
    message_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    message_->hide();
    box->addWidget(message_);
    // The words of the wallet or of PGN Core, whole, for whoever wants to read them or send them to somebody.
    errorText_ = walletLabel({}, "quiet");
    errorText_->setObjectName("pgn-wallet-error-text");
    errorText_->setTextFormat(Qt::PlainText);
    errorText_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    errorText_->hide();
    box->addWidget(errorText_);
    auto* after = new QHBoxLayout;
    errorDetails_ = link("Show details", "pgn-wallet-error-details");
    errorDetails_->setCheckable(true);
    errorDetails_->setStyleSheet("QPushButton:checked{color:#69efc5;background:transparent;}");
    copyError_ = link("Copy details", "pgn-wallet-error-copy");
    for (auto* button : {errorDetails_, copyError_}) { button->hide(); after->addWidget(button); }
    nameSent_ = new QPushButton("Save to contacts…");
    nameSent_->setObjectName("pgn-wallet-name-sent");
    seeSent_ = new QPushButton("See it in History");
    seeSent_->setObjectName("pgn-wallet-see-sent");
    proofSent_ = new QPushButton("Copy proof of payment");
    proofSent_->setObjectName("pgn-wallet-proof-sent");
    proofSent_->setToolTip("The date, the amount, the address and the transaction, ready to be pasted in a message. Your note is not in it.");
    copySent_ = new QPushButton("Copy transaction ID");
    copySent_->setObjectName("pgn-wallet-copy-sent");
    for (auto* button : {nameSent_, seeSent_, proofSent_, copySent_}) { button->hide(); after->addWidget(button); }
    after->addStretch();
    box->addLayout(after);
    top->addWidget(form_, 13, Qt::AlignTop);

    summary_ = walletCard();
    auto* summaryBox = new QVBoxLayout(summary_);
    summaryBox->setContentsMargins(18, 14, 18, 14);
    summaryBox->setSpacing(10);
    summaryBox->addWidget(walletLabel("This payment", "title"));
    facts_ = new WalletFacts;
    from_ = facts_->add("From");
    from_->setObjectName("pgn-wallet-send-from");
    from_->setTextFormat(Qt::PlainText);
    to_ = facts_->add("To", "—", true);
    to_->setObjectName("pgn-wallet-send-to");
    amount_ = facts_->add("Amount", "—", true);
    feeFact_ = facts_->add("Network fee", "—", true);
    feeFact_->setObjectName("pgn-wallet-send-fee");
    total_ = facts_->add("Total", "—", true);
    total_->setObjectName("pgn-wallet-send-total");
    leftAfter_ = facts_->add("Left after", "—", true);
    leftAfter_->setObjectName("pgn-wallet-send-left");
    feeTold_.roll = new WalletRoll(feeFact_);
    totalTold_.roll = new WalletRoll(total_);
    leftTold_.roll = new WalletRoll(leftAfter_);
    summaryBox->addWidget(facts_);
    auto* side = new QVBoxLayout;
    side->setSpacing(12);
    side->addWidget(summary_);
    way_ = new WalletFlowView(unit_, true);
    way_->onSee = [this](const QString& txid) { if (onSee) onSee(txid); };
    way_->hide();
    side->addWidget(way_);
    side->addStretch();
    top->addLayout(side, 9);
    whole->addLayout(top);
    people_ = new PayeePanel(book_, journal_, unit_);
    people_->onChoose = [this](const QString& address) { payTo(address); };
    people_->onAgain = [this](const JournalPayment& payment) { payAgain(payment); };
    people_->onContacts = [this] { if (onContacts) onContacts(); };
    whole->addWidget(people_, 1);

    askPassphrase = [this](const QString& problem) {
        bool okay = false;
        const auto text = QInputDialog::getText(this, "Unlock " + payer_.title, (problem.isEmpty() ? QString{} : problem + "\n") +
                                                "Passphrase of this wallet. It opens for this payment only.", QLineEdit::Password, {}, &okay);
        return okay ? text : QString{};
    };
    addRow();
    planClock_.setSingleShot(true);
    connect(&planClock_, &QTimer::timeout, this, [this] { plan(); });
    connect(add_, &QPushButton::clicked, this, [this] {
        begun();
        auto* row = addRow();
        check();
        QTimer::singleShot(0, row->address, [this, row] { scroll_->ensureWidgetVisible(row->box); row->address->setFocus(Qt::OtherFocusReason); });
    });
    connect(note_, &QLineEdit::textEdited, this, [this] { begun(); });
    connect(note_, &QLineEdit::returnPressed, this, [this] { review(); });
    connect(fees_, &QButtonGroup::idClicked, this, [this](int choice) {
        fee_->setVisible(choice == FeeCustom);
        if (choice != FeeAutomatic && !lowestFee_) readLowestFee();
        if (choice == FeeCustom) fee_->setFocus();
        check();
    });
    connect(fee_, &QLineEdit::textChanged, this, [this] { check(); });
    connect(fee_, &QLineEdit::returnPressed, this, [this] { review(); });
    connect(send_, &QPushButton::clicked, this, [this] { review(); });
    connect(retry_, &QPushButton::clicked, this, [this] { retrySaved(); });
    connect(nameSent_, &QPushButton::clicked, this, [this] { openContactDialog(this, testnet_, sentTo_, {}, [this](const wallet::Contact&) { nameSent_->hide(); }); });
    connect(seeSent_, &QPushButton::clicked, this, [this] { if (onSee) onSee(sent_); });
    connect(errorDetails_, &QPushButton::clicked, this, [this] { presentDetails(); });
    bindWalletCopy(copyError_, [this] { return errorText_->text(); });
    bindWalletCopy(copySent_, [this] { return sent_; });
    bindWalletCopy(proofSent_, [this] { const auto payment = journal_.payment(sent_); return payment && !payment->guessed ? paymentProof(*payment, unit_) : sent_; });
    auto* key = new QShortcut(QKeySequence("Ctrl+Return"), this, nullptr, nullptr, Qt::WidgetWithChildrenShortcut);
    connect(key, &QShortcut::activated, this, [this] { review(); });
    book_.watch(this, [this] { check(); });
    check();
}
WalletSendPage::~WalletSendPage() { qDeleteAll(rows_); }

// ---- The recipients ----------------------------------------------------------------------------------------------
WalletSendPage::Row* WalletSendPage::addRow()
{
    auto* row = new Row;
    row->box = new QWidget;
    row->box->setProperty("walletPlain", true);
    row->line = new QBoxLayout(QBoxLayout::LeftToRight, row->box);
    row->line->setContentsMargins(0, 0, 0, 0);
    row->line->setSpacing(10);
    const auto column = [&](int stretch) {
        auto* box = new QVBoxLayout;
        box->setSpacing(2);
        row->line->addLayout(box, stretch);
        return box;
    };
    auto* who = column(1);
    row->address = new WalletAddressEdit;
    row->address->setPlaceholderText("Name of a contact, or " + unit_ + " address");
    row->address->setMaxLength(4096); // a payment link carries its note
    row->address->setClearButtonEnabled(true);
    row->badge = row->address->addAction(QIcon{}, QLineEdit::LeadingPosition);
    row->badge->setVisible(false);
    row->address->setCompleter(new PayeeCompleter(book_, row->address));
    who->addWidget(row->address);
    row->state = walletLabel({}, "quiet");
    row->state->setTextFormat(Qt::PlainText);
    row->state->setMinimumHeight(20);
    who->addWidget(row->state);
    auto* much = column(0);
    auto* line = new QHBoxLayout;
    line->setSpacing(4);
    row->amount = new QLineEdit;
    row->amount->setPlaceholderText("0.0 " + unit_);
    row->amount->setMaxLength(64);
    row->amount->setMinimumWidth(150);
    line->addWidget(row->amount, 1);
    row->max = link("Max", "");
    row->max->setCheckable(true);
    row->max->setToolTip("Send everything that is available. The fee is taken out of it.");
    line->addWidget(row->max);
    row->remove = link(QStringLiteral("\u2715"), "");
    row->remove->setToolTip("Remove this recipient");
    row->remove->setStyleSheet("QPushButton{color:#9fc4c4;} QPushButton:hover{color:#e8fffb;}");
    auto cross = row->remove->font();
    cross.setStyleStrategy(QFont::NoSubpixelAntialias); // coloured edges made two equal crosses look different
    row->remove->setFont(cross);
    line->addWidget(row->remove);
    much->addLayout(line);
    row->fault = walletLabel({}, "attention");
    row->fault->setTextFormat(Qt::PlainText);
    row->fault->setMinimumHeight(20);
    much->addWidget(row->fault);
    rows_.append(row);
    rowsBox_->addWidget(row->box);
    const auto at = [this, row] { return int(rows_.indexOf(row)); };
    connect(row->address, &QLineEdit::textChanged, this, [this, row](const QString& text) { if (!text.isEmpty()) begun(); if (!filling_ && !followLink(*row, text)) check(); });
    connect(row->address, &QLineEdit::returnPressed, this, [this, row] { resolve(*row); row->amount->setFocus(); });
    connect(row->address, &QLineEdit::editingFinished, this, [this, row] { resolve(*row); });
    connect(row->amount, &QLineEdit::textEdited, this, [this, at] { begun(); typed(at()); });
    connect(row->amount, &QLineEdit::textChanged, this, [this] { if (!filling_) check(); });
    connect(row->amount, &QLineEdit::returnPressed, this, [this, at] {
        if (at() + 1 < rows_.size() && rows_[at() + 1]->address->text().isEmpty()) rows_[at() + 1]->address->setFocus();
        else review();
    });
    connect(row->max, &QPushButton::clicked, this, [this, at](bool on) { begun(); setMax(on ? at() : -1); });
    connect(row->remove, &QPushButton::clicked, row->box, [this, at] { removeRow(at()); }, Qt::QueuedConnection);
    nameRows();
    return row;
}
// A payment link pasted in the place of the address fills the line and the note. Nothing leaves without the review.
bool WalletSendPage::followLink(Row& row, const QString& text)
{
    if (!wallet::isPaymentLink(text)) return false;
    const auto link = wallet::readPaymentLink(text);
    if (!link) return false; // the line under the field says what is wrong
    const bool most = max_ == rows_.indexOf(&row);
    const auto typed = wallet::parsePgnTransfer(row.amount->text().trimmed());
    if (link->amount) {
        if (most) max_ = -1;
        row.amount->setText(formatAtomicPgn(*link->amount, true));
    } else if (most) { // the whole balance was meant for somebody else
        max_ = -1;
        row.amount->clear();
    }
    if (!link->message.isEmpty() && note_->text().isEmpty()) note_->setText(wallet::cleanContactText(link->message, wallet::PaymentJournal::NoteLength));
    row.address->setText(link->address);
    if (link->amount && (most || (typed && *typed != *link->amount)))
        say("The payment link changed the amount" + (most ? QString{} : " from " + formatAtomicPgn(*typed, true)) + " to " + formatAtomicPgn(*link->amount, true) + " " + unit_ + ".");
    else if (!link->amount && most) say("This link asks for no amount: write how much to send.");
    return true;
}
void WalletSendPage::dropRow(int index)
{
    auto* row = rows_.takeAt(index);
    row->box->hide();
    row->box->disconnect(this);
    for (auto* line : std::initializer_list<QLineEdit*>{row->address, row->amount}) line->disconnect(this);
    rowsBox_->removeWidget(row->box);
    row->box->deleteLater();
    delete row;
}
void WalletSendPage::removeRow(int index)
{
    if (index < 0 || rows_.size() < 2 || stage_ != Stage::Editing) return;
    if (max_ == index) max_ = -1; else if (max_ > index) --max_;
    dropRow(index);
    nameRows();
    rows_[std::min<int>(index, int(rows_.size()) - 1)]->address->setFocus(Qt::OtherFocusReason);
    check();
}
void WalletSendPage::nameRows()
{
    for (int i = 0; i < rows_.size(); ++i) {
        auto& row = *rows_[i];
        const auto suffix = i ? QString("-%1").arg(i + 1) : QString{}, who = rows_.size() > 1 ? QString(" %1").arg(i + 1) : QString{};
        row.address->setObjectName("pgn-wallet-recipient" + suffix);
        row.address->setAccessibleName("Recipient" + who);
        row.amount->setObjectName("pgn-wallet-amount" + suffix);
        row.amount->setAccessibleName("Amount" + who + " in " + unit_);
        row.max->setObjectName("pgn-wallet-max" + suffix);
        row.max->setAccessibleName("Send everything" + who);
        row.remove->setObjectName("pgn-wallet-remove" + suffix);
        row.remove->setAccessibleName("Remove recipient" + who);
        row.remove->setVisible(rows_.size() > 1);
        row.state->setObjectName("pgn-wallet-recipient-state" + suffix);
        row.fault->setObjectName("pgn-wallet-amount-state" + suffix);
    }
    arrange();
}
void WalletSendPage::arrange()
{
    if (rows_.isEmpty()) return;
    // One line for each recipient when the window has the room for a whole address; two lines otherwise.
    const bool wide = !isVisible() || form_->width() >= WideRow;
    int more = 0; // a warning on two lines pushes what follows, it is never cut
    for (auto* row : rows_)
        if (row->state->isVisible()) more = std::max(more, row->state->heightForWidth(row->state->width()) - row->state->fontMetrics().height() - 4);
    for (auto* row : rows_) {
        row->line->setDirection(wide ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
        row->line->setSpacing(wide ? 10 : 2);
        row->amount->setMinimumWidth(wide ? 190 : 150);
        row->box->setFixedHeight((wide ? 60 : 120) + more);
    }
    const int one = rows_.first()->box->height() + rowsBox_->spacing(), shown = std::min<int>(int(rows_.size()), wide ? 3 : 1);
    // Several people in a small window: the list of them takes the room of the shortcuts below.
    people_->setVisible(wide || rows_.size() == 1);
    scroll_->setFixedHeight(one * shown + (rows_.size() > shown ? one / 2 : 0));
    scroll_->setVerticalScrollBarPolicy(rows_.size() > shown ? Qt::ScrollBarAlwaysOn : Qt::ScrollBarAlwaysOff);
}
void WalletSendPage::follow(WalletFlowModel::Reading reading)
{
    reading.entries.removeIf([](const QJsonObject& entry) { return entry.value("category") != "send"; });
    way_->read(std::move(reading));
    presentWay();
}
// Only where it hides nothing: in a small window the form and the people come first, and Balances shows the same way.
void WalletSendPage::presentWay() { way_->setVisible(!way_->model().payments().isEmpty() && height() >= 520); }
void WalletSendPage::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    arrange();
    presentWay();
    QTimer::singleShot(0, this, [this] { arrange(); }); // once more with the width the texts have now
}
void WalletSendPage::focusFirst()
{
    auto& row = *rows_.first();
    (row.address->text().isEmpty() ? row.address : row.amount)->setFocus(Qt::OtherFocusReason);
}
// Someone who typed a name and pressed Enter, or went on to the amount, meant that contact.
void WalletSendPage::resolve(Row& row)
{
    const auto address = static_cast<PayeeCompleter*>(row.address->completer())->resolved(row.address->text());
    if (!address.isEmpty() && address != row.address->text()) row.address->setText(address);
}
// Known at once, without the node; the wallet that pays checks the address again before the review.
void WalletSendPage::presentAddress(Row& row)
{
    const auto text = row.address->text().trimmed();
    const auto check = wallet::checkAddress(text, testnet_);
    const auto say = [this, &row](const QString& state, const char* role) { setWalletRole(row.state, role); row.state->setText(state); row.state->setToolTip(plainTip(state)); arrange(); };
    const auto* contact = book_.find(text);
    row.badge->setVisible(contact);
    const auto twin = check.valid() && !contact ? book_.likeness(text) : wallet::AddressBook::Likeness{};
    row.address->tell(contact ? WalletAddressEdit::Kind::Known : twin ? WalletAddressEdit::Kind::Twin : WalletAddressEdit::Kind::Plain, row.badge,
                      contact ? contactBadge(contact->name, contact->color, 20) : QPixmap{}, twin.address);
    if (check.state == wallet::AddressState::Empty)
        return say(book_.contacts().isEmpty() ? "Paste the address or the payment link you were given." : "Type a name you saved, or paste an address.", "quiet");
    if (check.state == wallet::AddressState::NotAnAddress) {
        if (wallet::isPaymentLink(text)) return say("This payment link can't be read. Ask for it again, or paste the address alone.", "attention");
        const auto meant = static_cast<PayeeCompleter*>(row.address->completer())->resolved(text);
        return meant.isEmpty() ? say("Not an address, and not the name of a contact.", "attention") : say("Press Enter to choose " + book_.nameOf(meant) + ".", "quiet");
    }
    if (!check.valid()) return say(book_.fault({"\u2013", text}), "attention");
    for (auto* other : rows_) {
        if (other == &row) break;
        if (wallet::checkAddress(other->address->text().trimmed(), testnet_).script == check.script) return say("This recipient is already above. Put the two amounts together there.", "attention");
    }
    if (const auto waiting = waitingPayment(text, true); !waiting.isEmpty())
        return say("A payment here had no answer (" + waiting + "). Look in History first.", "attention");
    if (contact) return say("\u2713 " + contact->name + " · in your contacts", "good");
    // Both addresses are on screen, one above the other: the letters that differ are lit in the field.
    if (twin) return say("Careful: starts and ends like " + twin.of + ", but it is another address.\n" + twin.of.left(1).toUpper() + twin.of.mid(1) + ": " + twin.address, "attention");
    const auto before = journal_.paid(check.script);
    say(QString("\u2713 Valid %1 address · ").arg(testnet_ ? "testnet" : "mainnet") +
        (before.times ? "last paid " + walletWhen(before.last.toSecsSinceEpoch()) : QString("never paid from Horizon")), "good");
}

// ---- The amounts -------------------------------------------------------------------------------------------------
void WalletSendPage::typed(int index)
{
    auto* line = rows_[index]->amount;
    // A comma just typed becomes the point it stands for, before the eyes of who typed it. A pasted "1,000" stays as it
    // is and is refused: nobody can tell a thousand from one.
    const auto text = line->text();
    const int at = line->cursorPosition();
    if (at > 0 && text[at - 1] == ',' && text.count(',') == 1 && !text.contains('.') && at == text.size()) {
        const bool justTyped = text.size() - before_.value(line).size() == 1;
        if (justTyped) line->setText(text.chopped(1) + '.');
    }
    before_.insert(line, line->text());
    if (max_ == index) {
        max_ = -1;
        check();
    }
}
qint64 WalletSendPage::otherAmounts(int except) const
{
    qint64 sum = 0;
    for (int i = 0; i < rows_.size(); ++i) {
        if (i == except) continue;
        const auto amount = wallet::parsePgnTransfer(rows_[i]->amount->text().trimmed()).value_or(0);
        if (amount > 0 && amount <= core::PGN_MAX_SUPPLY_ATOMIC - sum) sum += amount;
    }
    return sum;
}
void WalletSendPage::setMax(int index)
{
    max_ = index;
    partialMax_ = false;
    if (index >= 0) {
        const QScopedValueRollback guard(filling_, true);
        rows_[index]->amount->clear();
    }
    check();
}
void WalletSendPage::setAvailable(std::optional<qint64> amount)
{
    if (whole_ == amount) return;
    whole_ = amount;
    useCoins(coins_); // the same coins, counted against the new balance
}
std::optional<PaymentAsk> WalletSendPage::asked() const
{
    PaymentAsk ask;
    qint64 sum = 0;
    if (!available_ || payer_.readOnly) return {};
    for (const auto& coin : coins_) ask.coins.append(QJsonObject{{"txid", coin.txid}, {"vout", coin.out}});
    for (int i = 0; i < rows_.size(); ++i) {
        const auto address = rows_[i]->address->text().trimmed();
        const auto known = wallet::checkAddress(address, testnet_);
        if (!known.valid()) return {};
        for (const auto& output : ask.outputs) if (wallet::checkAddress(output.address, testnet_).script == known.script) return {}; // in either spelling
        const auto amount = i == max_ ? std::optional(*available_ - otherAmounts(i)) : wallet::parsePgnTransfer(rows_[i]->amount->text().trimmed());
        if (!amount || *amount <= 0 || *amount > *available_ - sum) return {};
        sum += *amount;
        ask.outputs.append({address, *amount});
    }
    ask.feeFrom = max_;
    if (!payer_.light && fees_->checkedId() != FeeAutomatic) {
        const auto rate = fees_->checkedId() == FeeLowest ? lowestFee_ : wallet::parsePgnTransfer(fee_->text().trimmed());
        if (!rate || *rate <= 0 || (lowestFee_ && *rate < *lowestFee_)) return {}; // no node would pass it on
        ask.atomsPerKvb = rate;
    }
    return ask;
}
void WalletSendPage::check()
{
    for (int i = 0; i < rows_.size(); ++i) {
        auto& row = *rows_[i];
        presentAddress(row);
        const auto text = row.amount->text().trimmed();
        const auto amount = wallet::parsePgnTransfer(text);
        QString fault;
        if (i != max_ && !text.isEmpty()) {
            if (text.contains(',')) fault = "Use a point for the decimals.";
            else if (!amount || *amount <= 0) fault = "Above zero, 10 decimals at most.";
            else if (available_ && *amount > *available_ - otherAmounts(i)) fault = coins_.isEmpty() ? "More than you have." : "More than the coins you chose.";
        }
        setWalletRole(row.fault, fault.isEmpty() ? "quiet" : "attention");
        row.fault->setText(!fault.isEmpty() ? fault : i == max_ ? QString(partialMax_ ? "Eight coins at most" : "Everything, less the fee") : QString{});
        row.max->setChecked(i == max_);
        row.max->setEnabled(available_.value_or(0) > 0 && !payer_.readOnly);
    }
    availableText_->setText((coins_.isEmpty() ? QString("Available ") : coins_.size() == 1 ? QString("In the coin you chose: ") : QString("In the %1 coins you chose: ").arg(coins_.size())) + (available_ ? shownMoney(formatAtomicPgn(*available_, true)) : QString("—")) + " " + unit_);
    availableText_->setToolTip(available_ ? shownMoney(formatAtomicPgn(*available_)) + " " + unit_ : QString{});
    add_->setVisible(!payer_.light);
    add_->setEnabled(rows_.size() < MostRecipients);
    feeRow_->setVisible(!payer_.light);
    QString rate;
    if (fees_->checkedId() == FeeCustom && !fee_->text().trimmed().isEmpty()) {
        const auto typedRate = wallet::parsePgnTransfer(fee_->text().trimmed());
        if (!typedRate || *typedRate <= 0) rate = "A number above zero, with a point.";
        else if (lowestFee_ && *typedRate < *lowestFee_) rate = "Below the least that nodes accept: " + formatAtomicPgn(*lowestFee_, true) + ".";
    }
    setWalletRole(feeState_, rate.isEmpty() ? "quiet" : "attention");
    feeState_->setText(rate);

    const auto ask = asked();
    if (stage_ == Stage::Editing && ask != plannedAsk_) {
        plan_.reset();
        plannedAsk_.reset();
        planError_.clear();
        planDetails_.clear();
        wantReview_ = false; // it was wanted for what the form said then
        ++planGeneration_;
        if (ask) planClock_.start(max_ >= 0 ? 0 : 350); else planClock_.stop();
    }
    presentSummary();
}
void WalletSendPage::presentSummary()
{
    const auto money = [this](qint64 value) { return formatAtomicPgn(value) + " " + unit_; };
    from_->setText(payer_.title);
    QList<PaymentOutput> outputs;
    for (int i = 0; i < rows_.size(); ++i) {
        const auto address = rows_[i]->address->text().trimmed();
        if (wallet::checkAddress(address, testnet_).valid())
            outputs.append({address, plan_ && i < plan_->outputs.size() ? plan_->outputs[i].amount : wallet::parsePgnTransfer(rows_[i]->amount->text().trimmed()).value_or(0)});
    }
    const auto strong = [](const QString& text) { return "<span style=\"font:600 13px 'Segoe UI'\">" + text.toHtmlEscaped() + "</span>"; };
    if (outputs.isEmpty()) to_->setText("—");
    else if (rows_.size() == 1) {
        const auto name = book_.nameOf(outputs.first().address);
        to_->setText((name.isEmpty() ? QString{} : strong(name) + "<br>") + walletBreakable(outputs.first().address));
    } else {
        QStringList lines;
        // Two contacts of the same name are told apart by their address, as one without a name is.
        const auto alone = [this](const QString& name) { return std::ranges::count(book_.contacts(), name, &wallet::Contact::name) < 2; };
        const int most = people_->isHidden() ? 3 : 6; // an address without a name takes a second line, whole
        int told = 0;
        for (const auto& output : outputs) {
            const auto name = book_.nameOf(output.address);
            const bool clear = !name.isEmpty() && alone(name);
            if (told && lines.size() + (clear ? 1 : 2) > most) break;
            lines.append(strong(name.isEmpty() ? QString("Not in your contacts") : name) + "&nbsp;&nbsp;" + (output.amount > 0 ? formatAtomicPgn(output.amount, true) : QString("—")));
            if (!clear) lines.append(walletBreakable(output.address));
            ++told;
        }
        if (outputs.size() > told) lines.append(QString("and %1 more").arg(outputs.size() - told));
        to_->setText(lines.join("<br>"));
    }
    qint64 sum = 0;
    for (const auto& output : outputs) sum += std::clamp<qint64>(output.amount, 0, core::PGN_MAX_SUPPLY_ATOMIC - sum);
    amount_->setText(sum > 0 ? money(sum) : QString("—"));
    const bool heavy = plan_ && plan_->fee > sum / 10;
    setWalletRole(feeFact_, heavy || !planError_.isEmpty() ? "attention" : "value");
    // From the figure the wallet gave before to the one it gives now: only the digits that differ turn. While it is
    // asked, and for the first figure of a form, the words are only written.
    const auto write = [this](Told& told, QLabel* label, const QString& words) {
        if (!asked()) told.last.clear();
        if (label->text() == words) return;
        told.roll->movement().finish(); // a figure that no longer holds leaves at once
        const bool turns = plan_ && stage_ == Stage::Editing && !told.last.isEmpty() && told.last != words;
        if (turns) label->setText(told.last); // never painted: the start of the movement
        if (turns) told.roll->change([&] { label->setText(words); }, 260); else label->setText(words);
        if (plan_) told.last = words;
    };
    write(feeTold_, feeFact_, plan_ ? money(plan_->fee) + (heavy ? " · high for this amount" : "") : !planError_.isEmpty() ? planError_
        : asked() ? QString("Asking the wallet…") : QString("—"));
    write(totalTold_, total_, plan_ ? money(plan_->total()) : QString("—"));
    write(leftTold_, leftAfter_, plan_ && whole_ ? shownMoney(formatAtomicPgn(std::max<qint64>(0, *whole_ - plan_->total()))) + " " + unit_ : QString("—"));
    static constexpr const char* names[]{"Review payment…", "Review payment…", "Signing…", "Sending…"};
    send_->setMinimumWidth(stage_ == Stage::Editing ? 0 : send_->width()); // the shorter words do not make it shrink
    send_->setText(names[int(stage_)]);
    // While a payment leaves, the form shows that payment and nothing else can be typed in it.
    const bool leaving = stage_ == Stage::Signing || stage_ == Stage::Sending;
    const bool sent = stage_ == Stage::Editing && !sent_.isEmpty();
    presentDetails();
    send_->tell(stage_ == Stage::Signing ? WalletSendButton::Fact::Signing : stage_ == Stage::Sending ? WalletSendButton::Fact::Sending : sent ? WalletSendButton::Fact::Sent : WalletSendButton::Fact::None);
    for (auto* row : rows_) for (auto* line : std::initializer_list<QLineEdit*>{row->address, row->amount}) line->setReadOnly(leaving);
    note_->setReadOnly(leaving);
    send_->setEnabled(stage_ == Stage::Editing && !leaving_ && asked() && planError_.isEmpty());
    safe_->setText(payer_.readOnly ? "This wallet is read only: it holds no key and can't pay."
        : sent ? payer_.light ? "The network has it." : "Your node has it. They will see it in a moment."
        : stage_ == Stage::Sending && !payer_.light ? "Signed on this computer." : "Nothing leaves before you confirm the review.");
}

// ---- The coins, chosen by hand -------------------------------------------------------------------------------------
void WalletSendPage::chooseCoins()
{
    if (!payer_.request || payer_.light || stage_ != Stage::Editing) return;
    choose_->setEnabled(false);
    const QPointer<WalletSendPage> weak(this);
    payer_.request("listunspent", {}, [weak, generation = generation_](QJsonValue value, QString error) {
        if (!weak) return;
        weak->choose_->setEnabled(true);
        if (!weak->current(generation) || weak->stage_ != Stage::Editing) return;
        if (!error.isEmpty() || !value.isArray()) return weak->say("The coins of this wallet could not be read. PGN Core chooses them, as usual.");
        QSet<QString> chosen;
        for (const auto& coin : weak->coins_) chosen.insert(coin.id());
        auto* dialog = new WalletCoinsDialog(walletCoins(value.toArray()), chosen, weak->unit_, weak->book_, weak);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->onChosen = [weak, generation](const QList<WalletCoin>& coins) { if (weak && weak->current(generation)) weak->useCoins(coins); };
        weak->picking_ = dialog;
        dialog->open();
    });
}
void WalletSendPage::useCoins(const QList<WalletCoin>& coins)
{
    coins_ = coins;
    qint64 sum = 0;
    for (const auto& coin : coins_) sum += coin.amount;
    available_ = coins_.isEmpty() || !whole_ ? whole_ : std::optional(sum);
    choose_->setText(coins_.isEmpty() ? "Choose coins\u2026" : coins_.size() == 1 ? QString("1 coin chosen\u2026") : QString("%1 coins chosen\u2026").arg(coins_.size()));
    check();
}
// ---- The fee, known before the review ----------------------------------------------------------------------------
void WalletSendPage::readLowestFee()
{
    if (!payer_.request) return;
    const QPointer<WalletSendPage> weak(this);
    payer_.request("getmempoolinfo", {}, [weak, generation = generation_](QJsonValue value, QString error) {
        if (!weak || !weak->current(generation) || !error.isEmpty()) return;
        const auto info = value.toObject();
        const auto least = std::max(info.value("mempoolminfee").toDouble(), info.value("minrelaytxfee").toDouble());
        const auto atoms = qint64(std::ceil(least * std::pow(10., core::PGN_DECIMAL_PLACES) - 1e-3));
        if (atoms <= 0) return;
        weak->lowestFee_ = atoms;
        weak->check();
    });
}
void WalletSendPage::plan()
{
    const auto ask = asked();
    if (!ask || stage_ != Stage::Editing || !payer_.request) return;
    plannedAsk_ = ask;
    const auto turn = ++planGeneration_;
    const QPointer<WalletSendPage> weak(this);
    const auto going = [weak, turn, generation = generation_] { return weak && weak->current(generation) && weak->planGeneration_ == turn; };
    const auto answer = [weak, going](std::optional<PaymentPlan> plan, QString error) { if (going()) weak->planned(std::move(plan), error); };
    presentSummary();
    if (!payer_.light) return wallet::planCorePayment(payer_.request, *ask, answer);
    if (ask->feeFrom < 0) return wallet::planMiningPayment(payer_.request, ask->outputs.first(), answer);
    wallet::planMiningMaximum(payer_.request, ask->outputs.first().address, ask->outputs.first().amount, going, [weak, going](std::optional<PaymentPlan> plan, bool partial, QString error) {
        if (!going()) return;
        weak->partialMax_ = partial;
        weak->planned(std::move(plan), error);
        if (partial && weak->plan_)
            weak->say("Your Mining wallet joins eight coins at most in one payment. This is about the most it can send at once; send the rest with a second payment.");
    });
}
void WalletSendPage::planned(std::optional<PaymentPlan> plan, const QString& error)
{
    // The Mining wallet reads the chain for a few seconds and answers nothing else meanwhile: asked again by itself, and
    // the form goes on saying that it is asking.
    if (!plan && wallet::refusal::passing(error)) return planClock_.start(1000);
    plan_ = std::move(plan);
    planError_ = plan_ ? QString{} : plainError(error);
    planDetails_ = planError_ == error ? QString{} : error;
    if (plan_ && max_ >= 0) {
        const QScopedValueRollback guard(filling_, true);
        rows_[max_]->amount->setText(formatAtomicPgn(plan_->outputs[max_].amount, true));
    }
    const bool go = std::exchange(wantReview_, false);
    check();
    if (!plan_ && asked() && !planClock_.isActive()) planClock_.start(payer_.light ? 3 * askAgainMs : askAgainMs); // the Mining wallet works longer for each answer
    if (go && plan_) openReview();
}
QString WalletSendPage::plainError(const QString& error) const
{
    const auto has = [&](const char* text) { return error.contains(QLatin1String(text), Qt::CaseInsensitive); };
    if (has("Insufficient funds") || wallet::miningCannotCover(error)) {
        const auto ask = asked();
        return payer_.light && available_ && ask && ask->outputs.first().amount / 9 < *available_ / 10
            ? QString("Your Mining wallet joins eight coins at most in one payment. Send a smaller amount, or press Max.")
            : QString("The balance doesn't cover this amount and its fee. Press Max to send everything.");
    }
    if (has("lower than the minimum") || has("min relay fee")) return "Nodes don't pass on a fee that low. Choose Automatic or Lowest.";
    if (has("exceeds maximum") || has("max-fee-exceeded") || has("maxfeerate")) return "This fee is far too high. Choose Automatic.";
    if (has("dust") || has("amount is too small")) return "This amount is too small to be sent.";
    if (has("retry the saved payment")) return "A saved payment waits for its answer. Press Retry saved payment first.";
    if (wallet::refusal::beforeAsking(error)) return "PGN Core is not ready. Try again in a moment.";
    if (has("RPC read failed")) return payer_.light ? "The Mining wallet doesn't answer. Try again in a moment." : "PGN Core doesn't answer. Try again in a moment.";
    if (has("still reading") || has("still synchronizing")) return "The wallet is still reading the chain. Try again in a moment.";
    auto text = error;
    text.remove(QRegularExpression("^Core RPC error \\([^)]*\\): *"));
    return text.size() > 240 ? text.left(239) + QChar(0x2026) : text;
}

// ---- Review, signature, departure ---------------------------------------------------------------------------------
// "12.5 tPGN, today 14:20": the latest payment to this address that had no answer, from any wallet.
QString WalletSendPage::waitingPayment(const QString& recipient, bool covered) const
{
    const auto script = wallet::checkAddress(recipient, testnet_).script;
    const auto waiting = journal_.unansweredTo(script);
    if (waiting.isEmpty()) return {};
    qint64 amount = 0;
    for (const auto& output : waiting.first().outputs) if (wallet::checkAddress(output.address, testnet_).script == script) amount += output.amount;
    const auto sum = formatAtomicPgn(amount, true);
    return (covered ? shownMoney(sum) : sum) + " " + unit_ + ", " + walletWhen(waiting.first().at.toSecsSinceEpoch()).toLower();
}
void WalletSendPage::lostFound()
{
    lostNotice_->say("The payment that had no answer probably left: one of the same amount is in History.");
    presentPeople();
    check();
}
void WalletSendPage::review()
{
    if (leaving_) return finishInterrupted();
    book_.refresh(); // the names of the review are those of now
    for (auto* row : rows_) resolve(*row);
    if (stage_ != Stage::Editing) return;
    if (!asked()) {
        // Goes to what is missing instead of doing nothing.
        for (int i = 0; i < rows_.size(); ++i) {
            if (!wallet::checkAddress(rows_[i]->address->text().trimmed(), testnet_).valid()) return rows_[i]->address->setFocus(Qt::OtherFocusReason);
            if (i != max_ && wallet::parsePgnTransfer(rows_[i]->amount->text().trimmed()).value_or(0) <= 0) return rows_[i]->amount->setFocus(Qt::OtherFocusReason);
        }
        return;
    }
    if (!planError_.isEmpty()) return;
    sent_.clear();
    say({});
    if (!journalReady()) return;
    if (plan_ && plannedAsk_ == asked()) return openReview();
    wantReview_ = true;
    planClock_.stop();
    plan();
}
// Without its line in the journal, a payment whose answer is lost could be paid a second time without a word.
bool WalletSendPage::journalReady()
{
    // Readable too: the review warns about a payment to the same person that had no answer.
    if (!journal_.damaged() && (journal_.ready() || journal_.reopen()) && journal_.readable()) return true;
    if (!journal_.damaged()) {
        say("Horizon writes each payment down before it leaves, and can't open its list of payments just now. Another program may hold it, or the disk is full. Nothing was sent.");
        return false;
    }
    say("Nothing was sent.");
    lostNotice_->say("Horizon's list of your payments is damaged, and no payment leaves without being written down. The damaged file can be set aside. "
                     "Then look in History before you pay the same person again: Horizon will no longer know which payments had no answer.",
        "Start a new list", [this] {
            const auto aside = journal_.startAgain();
            lostNotice_->say(aside.isEmpty() ? QString("The damaged file could not be moved. Close the other programs that use it, then review the payment again.")
                                             : "A new list is started. The former file is kept: " + QDir::toNativeSeparators(aside), {}, {}, aside.isEmpty());
            say({});
            presentPeople();
            check();
        }, true);
    return false;
}
void WalletSendPage::unwritten()
{
    failed("Horizon writes each payment down before it leaves, and could not: the disk may be full, or another program holds its list of payments.");
}
static const QString ChangedPayment = QStringLiteral("This payment changed. Review it again.");
void WalletSendPage::openReview()
{
    WalletPaymentReview::Payment payment;
    payment.wallet = payer_.title;
    payment.unit = unit_;
    payment.fee = plan_->fee;
    payment.note = note_->text().trimmed();
    for (const auto& output : plan_->outputs) {
        WalletPaymentReview::Output line{output.address, output.amount, {}, {}, {}, {}, waitingPayment(output.address)};
        if (const auto* contact = book_.find(output.address)) {
            line.name = contact->name;
            line.badge = contactBadge(contact->name, contact->color, 26);
        } else line.twin = book_.likeness(output.address).of;
        line.firstTime = !journal_.paid(wallet::checkAddress(output.address, testnet_).script).times;
        payment.outputs.append(line);
    }
    stage_ = Stage::Reviewing;
    try {
        presentSummary();
        auto* dialog = new WalletPaymentReview(payment, this);
        review_ = dialog;
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        connect(dialog, &QDialog::finished, this, [this, generation = generation_, shown = plannedAsk_, fee = payment.fee](int result) {
            if (!current(generation)) return; // another wallet is on screen: nothing leaves
            if (result != QDialog::Accepted) {
                stage_ = Stage::Editing;
                return check();
            }
            // What leaves is what was read, or nothing.
            if (!plan_ || !shown || plannedAsk_ != shown || plan_->fee != fee) return failed(ChangedPayment);
            confirmed();
        });
        dialog->open();
    } catch (const std::bad_alloc&) { // no memory left for the review: the form is given back, as it was
        if (review_) { review_->disconnect(this); review_->deleteLater(); review_ = nullptr; }
        stage_ = Stage::Editing;
        say("Your computer is short of memory: the review could not open. Nothing was sent.");
        check();
    }
}
void WalletSendPage::confirmed()
{
    if (!plan_) return failed(ChangedPayment);
    if (payer_.light) return sendMining(0);
    if (payer_.locked) return passphrase({});
    sign();
}
// The passphrase comes last: after the choices, for this payment only (the wallet locks again by itself).
void WalletSendPage::passphrase(const QString& problem)
{
    const QPointer<WalletSendPage> weak(this);
    const auto generation = generation_;
    auto secret = askPassphrase(problem);
    if (!weak || !current(generation)) return;
    if (secret.isEmpty()) {
        stage_ = Stage::Editing;
        say("Nothing was sent: the wallet stayed locked. Your coins are where they were.");
        return check();
    }
    stage_ = Stage::Signing;
    presentSummary();
    payer_.request("walletpassphrase", {secret, 20}, [weak, generation, request = payer_.request](QJsonValue, QString error) {
        if (!weak || !weak->current(generation)) return error.isEmpty() ? wallet::lockAgain(request) : void();
        if (error.isEmpty()) return weak->sign(true);
        if (error.contains("incorrect", Qt::CaseInsensitive)) return weak->passphrase("That passphrase is not right.");
        weak->failed(error);
    });
    secret.fill(QChar(0));
}
// Whatever becomes of this payment, a wallet opened for it locks again.
void WalletSendPage::sign(bool opened)
{
    if (!plan_) {
        if (opened) wallet::lockAgain(payer_.request);
        return failed(ChangedPayment);
    }
    leaves(); // a signature cut short does not leave the page waiting for ever either
    stage_ = Stage::Signing;
    presentSummary();
    const QPointer<WalletSendPage> weak(this);
    wallet::signCorePayment(payer_.request, *plan_, [weak, opened, request = payer_.request, generation = generation_, departed = departure_](wallet::SignedPayment payment, QString error) {
        const auto go = [weak, generation, departed, payment, error] {
            if (!weak || !weak->current(generation) || weak->departure_ != departed) return; // signed for nothing: never sent
            weak->answered_ = true;
            if (error.contains("walletpassphrase")) { weak->leaving_ = false; return weak->passphrase("The wallet locked itself again."); }
            if (!error.isEmpty()) return weak->failed(error);
            weak->sendSigned(payment);
        };
        if (opened && error != QLatin1String(wallet::refusal::Changed)) wallet::lockAgain(request, go);
        else go();
    });
}
void WalletSendPage::leaves()
{
    leaving_ = true;
    answered_ = false;
    kept_ = 0;
    ++departure_;
    leavingFor_.start();
}
// A payment whose answer was cut short, or never came: it may have left. The form is emptied and the user is told.
void WalletSendPage::finishInterrupted()
{
    if (!leaving_ || (!answered_ && leavingFor_.elapsed() < unheardMs)) return;
    ++departure_; // an answer that would come after all is written down, and changes nothing on the screen
    retry_->setEnabled(true);
    message_->hide(); // cut short while it was being shown, it would stay half shown
    if (std::ranges::any_of(journal_.unanswered(payer_.key), [this](const JournalPayment& one) { return one.id == kept_; })) return lost({});
    stage_ = Stage::Editing;
    clearForm();
    if (!kept_) say("The wallet did not sign in time. Nothing was sent: your coins are where they were.");
    else if (sent_.isEmpty()) say("Your computer ran short of memory while this payment was leaving. Look in History before you send it again.");
    else say("Payment sent. Transaction " + sent_, "note-good"); // the wallet had named it
    leaving_ = false;
    presentPeople();
    check();
    if (onLeft) onLeft();
}
void WalletSendPage::sendSigned(const wallet::SignedPayment& payment)
{
    if (!plan_) return failed(ChangedPayment);
    leaves();
    stage_ = Stage::Sending;
    presentSummary();
    // Written before the payment leaves: whatever happens next, Horizon knows whom it was for and how to find it again.
    const auto kept = journal_.begin({0, {}, payer_.key, QDateTime::currentDateTime(), plan_->fee, note_->text().trimmed(), plan_->outputs, payment.txid});
    if (!kept) return unwritten();
    kept_ = kept;
    const QPointer<WalletSendPage> weak(this);
    payer_.request("sendrawtransaction", {payment.hex}, [weak, generation = generation_, departed = departure_, kept, txid = payment.txid](QJsonValue, QString error) {
        if (!weak) return;
        const bool here = weak->current(generation) && weak->departure_ == departed;
        if (here) weak->answered_ = true;
        const auto departure = error.isEmpty() ? wallet::Departure::Left : wallet::coreDeparture(error);
        // The answer is kept even when another wallet is on screen by now.
        if (departure == wallet::Departure::Left) weak->journal_.settle(kept, txid);
        else if (departure == wallet::Departure::Refused) weak->journal_.drop(kept);
        if (!here) return;
        if (departure == wallet::Departure::Left) weak->left(txid);
        else if (departure == wallet::Departure::Refused) weak->failed(error);
        else weak->lost(error);
    });
}
void WalletSendPage::sendMining(int attempt)
{
    if (!plan_) return failed(ChangedPayment);
    leaves();
    stage_ = Stage::Sending;
    presentSummary();
    const auto kept = journal_.begin({0, {}, payer_.key, QDateTime::currentDateTime(), plan_->fee, note_->text().trimmed(), plan_->outputs, {}});
    if (!kept) return unwritten();
    kept_ = kept;
    const QPointer<WalletSendPage> weak(this);
    payer_.request("commitPayment", {plan_->quote}, [weak, generation = generation_, departed = departure_, kept, attempt](QJsonValue value, QString error) {
        if (!weak) return;
        const bool here = weak->current(generation) && weak->departure_ == departed;
        if (here) weak->answered_ = true;
        const auto txid = value.toString();
        const auto departure = error.isEmpty() ? wallet::Departure::Left : wallet::miningDeparture(value, error);
        if (departure == wallet::Departure::Left) weak->journal_.settle(kept, txid);
        else if (departure == wallet::Departure::Refused) weak->journal_.drop(kept);
        if (!here) return;
        if (error.isEmpty()) return weak->left(txid);
        if (departure == wallet::Departure::Saved) {
            weak->send_->tell(WalletSendButton::Fact::Unknown);
            weak->stage_ = Stage::Editing;
            weak->say("Your payment is signed and saved, but the network has not answered yet. Press Retry saved payment: it is the same payment, it can't leave twice.");
            weak->setSavedPayment(true);
            weak->leaving_ = false;
            weak->presentPeople();
            return weak->check();
        }
        if (departure == wallet::Departure::Unknown) return weak->lost(error);
        // A block arrived since the review: the same payment, at the same fee, is prepared again without asking twice.
        if ((error.contains("network changed", Qt::CaseInsensitive) || error.contains("outputs changed", Qt::CaseInsensitive)) && attempt < 2) {
            weak->answered_ = false; // nothing left: what comes next is another try
            return wallet::planMiningPayment(weak->payer_.request, weak->plan_->outputs.first(), [weak, generation, departed, attempt](std::optional<PaymentPlan> plan, QString fault) {
                if (!weak || !weak->current(generation) || weak->departure_ != departed) return;
                if (!plan) return weak->failed(fault);
                if (plan->fee > weak->plan_->fee) return weak->failed("The fee went up since your review. Review the payment again.");
                weak->plan_ = plan;
                weak->sendMining(attempt + 1);
            });
        }
        weak->failed(error);
    });
}
void WalletSendPage::left(const QString& txid)
{
    stage_ = Stage::Editing;
    const auto outputs = plan_->outputs;
    const auto name = book_.nameOf(outputs.first().address);
    sent_ = txid;
    sentTo_ = outputs.size() == 1 ? outputs.first().address : QString{};
    const auto words = [this, txid, to = outputs.size() > 1 ? QString(" to %1 recipients").arg(outputs.size()) : name.isEmpty() ? QString{} : " to " + name, sum = formatAtomicPgn(plan_->total() - plan_->fee, true)] {
        return "Payment sent" + to + ": " + shownMoney(sum) + " " + unit_ + ". Transaction " + txid;
    };
    clearForm();
    say(words(), "note-good");
    sentWords_ = words;
    leaving_ = false;
    presentPeople();
    check();
    if (onLeft) onLeft();
}
void WalletSendPage::failed(const QString& error)
{
    send_->tell(WalletSendButton::Fact::Refused);
    stage_ = Stage::Editing;
    const auto said = plainError(error);
    plannedAsk_.reset();
    plan_.reset();
    say(said + " Nothing was sent: your coins are where they were.");
    if (said != error) sendDetails_ = error;
    leaving_ = false;
    presentPeople();
    check();
    if (onLeft) onLeft();
}
void WalletSendPage::lost(const QString& error)
{
    send_->tell(WalletSendButton::Fact::Unknown);
    stage_ = Stage::Editing;
    // The form is emptied: a second click must not be able to pay twice. The payment comes back if it never left.
    clearForm();
    lostNotice_->hide(); // it spoke of an earlier payment
    say(payer_.light ? "The Mining wallet stopped before it answered: the payment may still have left. Horizon watches the history and will say so here. Don't send it again before."
                     : "PGN Core didn't answer in time: the payment may have left. Horizon is looking for it and will say so here. No need to send it again.");
    sendDetails_ = error;
    leaving_ = false;
    presentPeople();
    check();
    if (onLeft) onLeft();
}
void WalletSendPage::lookForLost()
{
    if (payer_.light || stage_ == Stage::Sending || !payer_.request) return;
    const QPointer<WalletSendPage> weak(this);
    for (const auto& payment : journal_.unanswered(payer_.key)) {
        if (payment.expected.isEmpty()) continue;
        wallet::askCoreFate(payer_.request, journal_, payment, lostAfterSeconds, [weak, generation = generation_, payment](wallet::Fate fate, QString, QString) {
            if (!weak || !weak->current(generation)) return;
            const auto& to = payment.outputs.first().address;
            const auto name = weak->book_.nameOf(to);
            const auto what = [sum = formatAtomicPgn(payment.total(), true), rest = " " + weak->unit_ + " to " + (name.isEmpty() ? to : name) + (payment.outputs.size() > 1 ? QString(" and %1 more").arg(payment.outputs.size() - 1) : QString{})] { return "Your payment of " + shownMoney(sum) + rest; };
            const auto over = [&](std::function<QString()> text, const QString& action, std::function<void()> then) {
                if (weak->sent_.isEmpty()) weak->say({});
                weak->lostNotice_->say(std::move(text), action, std::move(then));
                weak->missing_.remove(payment.id);
                weak->presentPeople();
                if (weak->onLeft) weak->onLeft();
            };
            if (fate == wallet::Fate::Left) {
                weak->journal_.settle(payment.id, payment.expected);
                over([what] { return what() + " did leave. It is in History."; }, "See it", [weak, txid = payment.expected] { if (weak && weak->onSee) weak->onSee(txid); });
            } else if (fate == wallet::Fate::Never) {
                // Core answers and does not know it, after its own time limit for a payment; asked twice all the same.
                if (++weak->missing_[payment.id] < 2) return;
                weak->journal_.drop(payment.id);
                over([what] { return what() + " did not leave. No coin was taken."; }, "Fill the form again", [weak, payment] { if (weak) weak->payAgain(payment); });
            }
        });
    }
}
void WalletSendPage::askFate(const JournalPayment& payment, const QList<wallet::PaymentJournal::Seen>& history, std::function<void(wallet::Fate, QString)> reply)
{
    const QPointer<WalletSendPage> weak(this);
    const auto told = [weak, generation = generation_, payment, reply = std::move(reply)](wallet::Fate fate, QString txid, QString why) {
        if (!weak || !weak->current(generation)) return;
        if (fate == wallet::Fate::Left) weak->journal_.settle(payment.id, txid);
        if (fate == wallet::Fate::Never) weak->journal_.drop(payment.id);
        if (fate == wallet::Fate::Left || fate == wallet::Fate::Never) {
            weak->missing_.remove(payment.id);
            weak->presentPeople();
            weak->check();
        }
        reply(fate, why);
    };
    if (!payer_.request || stage_ == Stage::Signing || stage_ == Stage::Sending) return told(wallet::Fate::Unknown, {}, "A payment is leaving just now. Look again in a moment.");
    const auto ask = [this, payment, history](wallet::FateReply answer) {
        if (payer_.light) wallet::askMiningFate(payer_.request, journal_, payment, history, lostAfterSeconds, std::move(answer));
        else wallet::askCoreFate(payer_.request, journal_, payment, lostAfterSeconds, std::move(answer));
    };
    ask([weak, generation = generation_, told, ask](wallet::Fate fate, QString txid, QString why) {
        if (!weak || !weak->current(generation)) return;
        if (fate != wallet::Fate::Never) return told(fate, txid, why);
        QTimer::singleShot(weak->secondLookMs, weak, [weak, generation, told, ask] {
            if (!weak || !weak->current(generation)) return;
            if (weak->stage_ == Stage::Signing || weak->stage_ == Stage::Sending) return told(wallet::Fate::Unknown, {}, "A payment is leaving just now. Look again in a moment.");
            ask(told);
        });
    });
}
void WalletSendPage::retrySaved()
{
    const QPointer<WalletSendPage> weak(this);
    if (stage_ != Stage::Editing || leaving_) return;
    // A payment is leaving, as much as when it is sent: the form is closed until its answer has been told.
    sent_.clear();
    sentTo_.clear();
    say({});
    leaves();
    const auto lost = journal_.unanswered(payer_.key);
    kept_ = lost.size() == 1 ? lost.first().id : -1; // with several, nothing tells which one it is
    stage_ = Stage::Sending;
    presentSummary();
    retry_->setEnabled(false);
    payer_.request("retryPayment", {}, [weak, generation = generation_, departed = departure_](QJsonValue value, QString error) {
        if (!weak || !weak->current(generation) || weak->departure_ != departed) return; // the history will match it
        weak->answered_ = true;
        weak->retry_->setEnabled(true);
        weak->stage_ = Stage::Editing;
        if (!error.isEmpty()) weak->say(wallet::miningDeparture(value, error) == wallet::Departure::Saved ? QString("The network still doesn't answer. Your payment stays saved: try again in a moment.") : error);
        else if (const auto txid = value.toString(); !txid.isEmpty()) {
            // The saved payment is the one that had no answer, unless Horizon knows this transaction already (a second
            // press). With several, only the history can tell which one it is.
            auto kept = weak->journal_.payment(txid);
            if (const auto waiting = weak->journal_.unanswered(weak->payer_.key); !kept && waiting.size() == 1) {
                weak->journal_.settle(waiting.first().id, txid, true); // very likely, and no proof
                kept = waiting.first();
            }
            weak->sent_ = txid;
            weak->sentTo_ = kept ? kept->outputs.first().address : QString{};
            weak->setSavedPayment(false);
            weak->clearForm();
            weak->say("Payment sent. Transaction " + txid, "note-good");
            weak->presentPeople();
        }
        weak->leaving_ = false;
        weak->check();
        if (weak->onLeft) weak->onLeft();
    });
}
void WalletSendPage::say(const QString& text, const char* role)
{
    setWalletRole(message_, role);
    sentWords_ = {};
    message_->setText(text.size() > 600 ? text.left(599) + QChar(0x2026) : text);
    sendDetails_ = text.size() > 600 ? text : QString{};
    presentDetails();
    message_->setVisible(!text.isEmpty());
    const bool sent = !sent_.isEmpty() && !text.isEmpty();
    for (auto* button : {copySent_, seeSent_, proofSent_}) button->setVisible(sent);
    nameSent_->setVisible(sent && !sentTo_.isEmpty() && !book_.find(sentTo_));
}

// The details of the payment that failed, or else of the fee that could not be told.
void WalletSendPage::presentDetails()
{
    const auto& details = sendDetails_.isEmpty() && message_->isHidden() ? planDetails_ : sendDetails_;
    if (errorText_->text() != details) errorDetails_->setChecked(false);
    errorText_->setText(details);
    const bool open = !details.isEmpty() && errorDetails_->isChecked();
    errorDetails_->setVisible(!details.isEmpty());
    errorDetails_->setText(open ? "Hide details" : "Show details");
    copyError_->setVisible(open);
    errorText_->setVisible(open);
}

// ---- From the outside --------------------------------------------------------------------------------------------
// The first letter of the next payment puts away what was said of the last one: nobody must believe that what is being
// written has left. It stays in "Latest payments" and in History.
void WalletSendPage::begun()
{
    if (filling_ || sent_.isEmpty() || stage_ != Stage::Editing) return;
    sent_.clear();
    sentTo_.clear();
    say({});
    presentSummary();
}
void WalletSendPage::clearForm()
{
    const QScopedValueRollback guard(filling_, true);
    max_ = -1;
    partialMax_ = false;
    while (rows_.size() > 1) dropRow(int(rows_.size()) - 1);
    nameRows();
    rows_.first()->address->clear();
    rows_.first()->amount->clear();
    before_.clear();
    note_->clear();
    plan_.reset();
    plannedAsk_.reset();
    planError_.clear();
    planDetails_.clear();
    wantReview_ = false;
    useCoins({}); // the coins chosen belong to one payment
}
void WalletSendPage::setWallet(const Payer& payer)
{
    forget();
    payer_ = payer;
    fees_->button(FeeAutomatic)->setChecked(true);
    fee_->clear();
    fee_->hide();
    lowestFee_.reset();
    presentPeople();
    check();
}
void WalletSendPage::describe(const QString& key, const QString& title, bool locked, bool readOnly)
{
    const bool other = key != payer_.key, changed = readOnly != payer_.readOnly;
    payer_.key = key;
    payer_.title = title;
    payer_.locked = locked;
    payer_.readOnly = readOnly;
    if (other) presentPeople();
    if (changed) check(); else presentSummary();
}
void WalletSendPage::setSavedPayment(bool pending) { retry_->setVisible(pending); }
void WalletSendPage::forget()
{
    ++generation_;
    ++planGeneration_;
    send_->forget();
    way_->forget();
    presentWay();
    if (picking_) picking_->reject();
    if (review_) review_->reject(); // a review belongs to the wallet it was opened for
    stage_ = Stage::Editing;
    leaving_ = false;
    wantReview_ = false;
    planClock_.stop();
    clearForm();
    available_.reset();
    whole_.reset();
    sent_.clear();
    sentTo_.clear();
    missing_.clear();
    retry_->hide();
    retry_->setEnabled(true);
    lostNotice_->hide();
    say({});
    check();
}
void WalletSendPage::payTo(const QString& address, std::optional<qint64> amount)
{
    if (stage_ != Stage::Editing) return;
    wantReview_ = false;
    sent_.clear();
    say({});
    // In a payment to several people, a contact clicked goes to the first empty line.
    Row* row = rows_.size() == 1 ? rows_.first() : nullptr;
    for (auto* one : rows_) if (!row && one->address->text().isEmpty()) row = one;
    if (!row) row = rows_.size() < MostRecipients ? addRow() : rows_.last();
    row->address->setText(address);
    if (amount) {
        max_ = -1;
        row->amount->setText(formatAtomicPgn(*amount, true));
    } else if (max_ == rows_.indexOf(row)) { // the whole balance was meant for somebody else
        max_ = -1;
        row->amount->clear();
        say("Max was for the former recipient: write how much to send.");
    }
    check();
    row->amount->setFocus(Qt::OtherFocusReason);
    row->amount->selectAll();
}
void WalletSendPage::payAgain(const JournalPayment& payment)
{
    if (stage_ != Stage::Editing || payment.outputs.isEmpty()) return;
    sent_.clear();
    say({});
    clearForm();
    const auto count = payer_.light ? 1 : std::min<int>(int(payment.outputs.size()), MostRecipients);
    while (rows_.size() < count) addRow();
    for (int i = 0; i < count; ++i) {
        rows_[i]->address->setText(payment.outputs[i].address);
        rows_[i]->amount->setText(formatAtomicPgn(payment.outputs[i].amount, true));
    }
    note_->setText(payment.note);
    check();
    rows_.first()->amount->setFocus(Qt::OtherFocusReason);
    rows_.first()->amount->selectAll();
}
void WalletSendPage::redraw()
{
    if (sentWords_) message_->setText(sentWords_());
    lostNotice_->redraw();
    check();
    presentPeople();
    way_->redraw();
}
void WalletSendPage::presentPeople() { people_->present(payer_.key); }
}
