#include "ui/wallet_speed_up.h"
#include "ui/wallet_contacts.h"
#include <QScrollArea>

namespace pgn::ui {
namespace speedup = wallet::speedup;
namespace { enum FeeChoice { FeeAutomatic, FeeLowest, FeeCustom }; }

WalletSpeedUpDialog::WalletSpeedUpDialog(const Payer& payer, const QString& txid, const wallet::AddressBook& book, wallet::PaymentJournal& journal, QWidget* parent)
    : QDialog(parent), payer_(payer), txid_(txid), book_(book), journal_(journal)
{
    setObjectName("pgn-wallet-speed-up");
    setWindowTitle("Speed up payment");
    setStyleSheet("QDialog{background:#04161b;}" + WalletPanelStyle());
    setModal(true);
    setFixedWidth(580);
    auto* box = new QVBoxLayout(this);
    box->setContentsMargins(24, 20, 24, 18);
    box->setSpacing(12);
    auto* title = walletLabel("Speed up this payment?");
    title->setStyleSheet("font:600 16px 'Segoe UI';color:#e8fffb;");
    box->addWidget(title);
    box->addWidget(walletLabel("The same payment, with a higher fee, takes the place of the one that waits. Both use the same coins, so only one of them can ever arrive: nobody is paid twice."));
    auto* people = new QWidget;
    people->setProperty("walletPlain", true);
    people_ = new QVBoxLayout(people);
    people_->setContentsMargins(0, 0, 0, 0);
    people_->setSpacing(6);
    box->addWidget(people);
    choice_ = new QWidget;
    choice_->setProperty("walletPlain", true);
    auto* line = new QHBoxLayout(choice_);
    line->setContentsMargins(0, 0, 0, 0);
    line->setSpacing(6);
    line->addWidget(walletLabel("New fee"));
    fees_ = new QButtonGroup(this);
    const std::pair<const char*, const char*> choices[]{{"Automatic", "PGN Core's choice for today, and at least twice the present fee."},
                                                        {"Lowest", "The least that nodes accept to replace a payment."},
                                                        {"Custom", "Your own fee, in coins for 1,000 bytes."}};
    for (int i = 0; i < 3; ++i) {
        auto* chip = new QPushButton(choices[i].first);
        chip->setCheckable(true);
        chip->setAutoDefault(false);
        chip->setObjectName(QString("pgn-wallet-speed-up-fee-%1").arg(i));
        chip->setProperty("walletRole", "choice");
        chip->setToolTip(choices[i].second);
        chip->setCursor(Qt::PointingHandCursor);
        fees_->addButton(chip, i);
        line->addWidget(chip);
    }
    fees_->button(FeeAutomatic)->setChecked(true);
    rate_ = new QLineEdit;
    rate_->setObjectName("pgn-wallet-speed-up-rate");
    rate_->setPlaceholderText(payer_.unit + " for 1,000 bytes");
    rate_->setAccessibleName("Fee in " + payer_.unit + " for 1,000 bytes");
    rate_->setMaxLength(64);
    rate_->setMaximumWidth(190);
    rate_->hide();
    line->addWidget(rate_);
    line->addStretch(1);
    box->addWidget(choice_);
    rateState_ = walletLabel({}, "attention");
    rateState_->setObjectName("pgn-wallet-speed-up-rate-state");
    rateState_->hide();
    box->addWidget(rateState_);
    facts_ = new WalletFacts;
    auto* from = facts_->add("From", payer_.title);
    from->setTextFormat(Qt::PlainText);
    amount_ = facts_->add("Amount", {}, true);
    before_ = facts_->add("Fee now", {}, true);
    before_->setObjectName("pgn-wallet-speed-up-before");
    after_ = facts_->add("New fee", {}, true);
    after_->setObjectName("pgn-wallet-speed-up-after");
    more_ = facts_->add("You add", {}, true);
    more_->setObjectName("pgn-wallet-speed-up-more");
    totalBefore_ = facts_->add("Total now", {}, true);
    total_ = facts_->add("New total", {}, true);
    total_->setObjectName("pgn-wallet-speed-up-total");
    box->addWidget(facts_);
    message_ = walletLabel({}, "note");
    message_->setObjectName("pgn-wallet-speed-up-message");
    message_->setTextFormat(Qt::PlainText); // the words of a node may be in it
    message_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    box->addWidget(message_);
    auto* row = new QHBoxLayout;
    row->addStretch();
    cancel_ = new QPushButton("Cancel");
    cancel_->setObjectName("pgn-wallet-speed-up-cancel");
    cancel_->setDefault(true);
    send_ = new QPushButton("Speed up");
    send_->setObjectName("pgn-wallet-speed-up-send");
    send_->setProperty("pgn_primary", true);
    send_->setAutoDefault(false);
    send_->setMinimumWidth(124);
    row->addWidget(cancel_);
    row->addWidget(send_);
    box->addLayout(row);
    connect(cancel_, &QPushButton::clicked, this, &QDialog::reject);
    connect(send_, &QPushButton::clicked, this, [this] { confirmed(); });
    connect(fees_, &QButtonGroup::idClicked, this, [this](int choice) {
        rate_->setVisible(choice == FeeCustom);
        if (choice == FeeCustom) rate_->setFocus();
        check();
    });
    typing_.setSingleShot(true);
    typing_.setInterval(350);
    connect(&typing_, &QTimer::timeout, this, [this] { if (const auto rate = askedRate()) quote(rate); });
    connect(rate_, &QLineEdit::textChanged, this, [this] { check(); });
    connect(&clock_, &QTimer::timeout, this, [this] { if (--left_ <= 0) clock_.stop(); present(); });
    cancel_->setFocus();
    present();
    const QPointer<WalletSpeedUpDialog> weak(this);
    wallet::readWaitingPayment(payer_.request, txid_, [weak](std::optional<wallet::WaitingPayment> payment, QString why) {
        if (!weak || weak->stage_ != Stage::Reading) return;
        if (!payment) return weak->over(why, "note");
        weak->waiting(*payment);
    });
}
void WalletSpeedUpDialog::reject()
{
    if (stage_ == Stage::Leaving) return; // it is told what became of it, a moment later
    QDialog::reject();
}
QString WalletSpeedUpDialog::plain(const QString& error)
{
    const auto has = [&](const char* text) { return error.contains(QLatin1String(text), Qt::CaseInsensitive); };
    if (wallet::refusal::beforeAsking(error)) return "PGN Core is busy. Try again in a moment.";
    if (has("RPC read failed")) return speedup::Silent;
    if (has("insufficient fee") || has("rejecting replacement") || has("less fees") || has("lower than the minimum") || has("min relay fee")) return "Nodes don't accept a replacement at this fee. Choose Automatic, or a higher one.";
    if (has("exceeds maximum") || has("max-fee-exceeded") || has("maxfeerate") || has("too high")) return "This fee is far too high. Choose Automatic.";
    auto text = error;
    text.remove(QRegularExpression("^Core RPC error \\([^)]*\\): *"));
    return text.left(240);
}
void WalletSpeedUpDialog::waiting(const wallet::WaitingPayment& payment)
{
    payment_ = payment;
    stage_ = Stage::Choosing;
    // In the spelling the user gave, when Horizon kept it: PGN Core writes the same address in another one.
    const auto kept = journal_.payment(txid_);
    const auto script = [this](const QString& address) { return wallet::checkAddress(address, payer_.testnet).script; };
    for (auto& output : payment_->outputs)
        if (kept) if (const auto paid = script(output.address); !paid.isEmpty()) for (const auto& one : kept->outputs) if (script(one.address) == paid) output.address = one.address;
    if (payment_->outputs.size() > 1) people_->addWidget(walletLabel(QString("%1 recipients").arg(payment_->outputs.size()), "quiet"));
    for (qsizetype i = 0; i < payment_->outputs.size(); ++i) {
        const auto& output = payment_->outputs[i];
        const auto name = book_.nameOf(output.address);
        if (!name.isEmpty() || payment_->outputs.size() > 1) {
            auto* who = walletLabel((name.isEmpty() ? QString("Not in your contacts") : name) + (payment_->outputs.size() > 1 ? " \u00b7 " + money(output.amount) : QString{}), "value");
            who->setTextFormat(Qt::PlainText);
            people_->addWidget(who);
        }
        auto* address = new WalletCodeLabel(walletBreakable(output.address));
        address->setObjectName("pgn-wallet-speed-up-recipient");
        address->setAccessibleName("To");
        address->setStyleSheet(walletMonoStyle(14));
        people_->addWidget(address);
    }
    // Everybody who is paid is there to be read before signing: a long list slides in its place.
    if (auto* people = people_->parentWidget(); payment_->outputs.size() > 3 && !people_->property("slides").toBool()) {
        people_->setProperty("slides", true);
        auto* slide = new QScrollArea;
        slide->setObjectName("pgn-wallet-speed-up-people");
        slide->setAccessibleName(QString("%1 recipients").arg(payment_->outputs.size()));
        slide->setWidgetResizable(true);
        slide->setFrameShape(QFrame::NoFrame);
        slide->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        slide->setStyleSheet("QScrollArea{background:transparent;border:0;}");
        slide->setFixedHeight(190);
        delete layout()->replaceWidget(people, slide);
        slide->setWidget(people);
        people->setAutoFillBackground(false);
        slide->viewport()->setAutoFillBackground(false);
        layout()->activate();
        resize(width(), std::max(height(), layout()->hasHeightForWidth() ? layout()->totalHeightForWidth(width()) : layout()->totalSizeHint().height()));
    }
    rate_->setToolTip("It pays " + wallet::formatAtomicPgn(payment_->rate, true) + " now. The least for a replacement is " + wallet::formatAtomicPgn(payment_->lowest, true) + ".");
    clock_.start(1000);
    check();
}
std::optional<qint64> WalletSpeedUpDialog::askedRate() const
{
    if (!payment_ || fees_->checkedId() == FeeLowest) return payment_ ? std::optional(payment_->lowest) : std::nullopt;
    const auto rate = wallet::parsePgnTransfer(rate_->text().trimmed());
    return rate && *rate >= payment_->lowest ? rate : std::nullopt;
}
void WalletSpeedUpDialog::check(bool keepWords)
{
    if (stage_ != Stage::Choosing) return;
    ++turn_;
    asking_ = false;
    plan_.reset();
    typing_.stop();
    if (!keepWords) say({});
    QString fault;
    const auto typed = rate_->text().trimmed();
    if (fees_->checkedId() == FeeAutomatic) quote({});
    else if (const auto rate = askedRate()) { if (fees_->checkedId() == FeeCustom) typing_.start(); else quote(rate); }
    else if (!typed.isEmpty()) fault = wallet::parsePgnTransfer(typed).value_or(0) <= 0 ? QString("A number above zero, with a point.")
        : "Below the least that nodes accept for a replacement: " + wallet::formatAtomicPgn(payment_->lowest, true) + ".";
    rateState_->setText(fault);
    rateState_->setVisible(!fault.isEmpty());
    present();
}
void WalletSpeedUpDialog::quote(std::optional<qint64> rate)
{
    const auto turn = ++turn_;
    asking_ = true;
    const QPointer<WalletSpeedUpDialog> weak(this);
    wallet::planFasterPayment(payer_.request, *payment_, rate, [weak, turn](std::optional<wallet::PaymentPlan> plan, QString error) {
        if (!weak || weak->turn_ != turn || weak->stage_ != Stage::Choosing) return;
        weak->asking_ = false;
        weak->plan_ = std::move(plan);
        if (!weak->plan_) weak->say(plain(error));
        weak->present();
    });
}
void WalletSpeedUpDialog::present()
{
    const bool known = payment_.has_value(), choosing = stage_ == Stage::Choosing;
    choice_->setVisible(choosing);
    if (!choosing) rateState_->hide();
    facts_->setVisible(known);
    if (known) {
        const auto sum = payment_->total() - payment_->fee;
        facts_->present(amount_, money(sum) + " \u00b7 unchanged");
        facts_->present(before_, money(payment_->fee));
        const bool heavy = plan_ && plan_->fee > sum / 10;
        setWalletRole(after_, heavy ? "attention" : "value");
        const auto none = asking_ ? QString("Asking the wallet\u2026") : QString("\u2014");
        facts_->present(after_, plan_ ? money(plan_->fee) + (heavy ? " \u00b7 high for this amount" : "") : none);
        facts_->present(more_, plan_ ? money(plan_->fee - payment_->fee) : QString("\u2014"));
        facts_->present(totalBefore_, money(payment_->total()));
        facts_->present(total_, plan_ ? money(plan_->total()) : QString("\u2014"));
    } else if (stage_ == Stage::Reading) say("Reading this payment\u2026");
    cancel_->setText(stage_ == Stage::Over ? "Close" : "Cancel");
    cancel_->setEnabled(stage_ != Stage::Leaving);
    send_->setVisible(stage_ != Stage::Over);
    send_->setEnabled(choosing && plan_ && left_ <= 0);
    send_->setText(stage_ == Stage::Leaving ? QString("Sending\u2026") : left_ > 0 && known ? QString("Speed up (%1)").arg(left_) : QString("Speed up"));
}
void WalletSpeedUpDialog::say(const QString& text, const char* role)
{
    setWalletRole(message_, role);
    message_->setText(text);
    message_->setVisible(!text.isEmpty());
}
void WalletSpeedUpDialog::over(const QString& text, const char* role)
{
    stage_ = Stage::Over;
    ++turn_;
    clock_.stop();
    typing_.stop();
    say(text, role);
    present();
    cancel_->setFocus();
}
// A block may have come while the user was reading: asked again before anything is signed.
void WalletSpeedUpDialog::confirmed()
{
    if (stage_ != Stage::Choosing || !plan_) return;
    stage_ = Stage::Leaving;
    ++turn_;
    say({});
    present();
    const QPointer<WalletSpeedUpDialog> weak(this);
    payer_.request("gettransaction", {txid_, true}, [weak](QJsonValue value, QString error) {
        if (!weak) return;
        if (!error.isEmpty()) return weak->refused(error);
        if (const auto why = wallet::whyNotFaster(value.toObject()); !why.isEmpty()) return weak->over(why, "note");
        if (weak->payer_.locked && weak->payer_.locked()) weak->passphrase({}); else weak->sign();
    });
}
// The passphrase comes last, and for this payment only: the wallet locks again by itself.
void WalletSpeedUpDialog::passphrase(const QString& problem)
{
    const QPointer<WalletSpeedUpDialog> weak(this);
    const auto ask = payer_.askPassphrase; // it outlives this window, which another wallet may close meanwhile
    auto secret = ask ? ask(problem) : QString{};
    if (!weak) return;
    if (secret.isEmpty()) return refused("The wallet stayed locked.", true);
    payer_.request("walletpassphrase", {secret, 20}, [weak, request = payer_.request](QJsonValue, QString error) {
        if (!weak) return error.isEmpty() ? wallet::lockAgain(request) : void();
        if (error.isEmpty()) return weak->sign(true);
        if (error.contains("incorrect", Qt::CaseInsensitive)) return weak->passphrase("That passphrase is not right.");
        weak->refused(error);
    });
    secret.fill(QChar(0));
}
// `opened`: by the passphrase of this payment. Whatever becomes of it, the wallet locks again.
void WalletSpeedUpDialog::sign(bool opened)
{
    const QPointer<WalletSpeedUpDialog> weak(this);
    wallet::signCorePayment(payer_.request, *plan_, [weak, opened, request = payer_.request, fee = plan_->fee](wallet::SignedPayment payment, QString error) {
        const auto go = [weak, payment, error, fee] {
            if (!weak) return; // the wallet on screen changed: signed for nothing, never sent
            if (error.contains("walletpassphrase")) return weak->passphrase("The wallet locked itself again.");
            if (!error.isEmpty()) return weak->refused(error);
            weak->send(payment, fee);
        };
        if (opened && error != QLatin1String(wallet::refusal::Changed)) wallet::lockAgain(request, go);
        else go();
    });
}
void WalletSpeedUpDialog::send(const wallet::SignedPayment& payment, qint64 fee)
{
    const QPointer<WalletSpeedUpDialog> weak(this);
    payer_.request("sendrawtransaction", {payment.hex}, [weak, journal = &journal_, former = txid_, txid = payment.txid, fee](QJsonValue, QString error) {
        const auto departure = error.isEmpty() ? wallet::Departure::Left : wallet::coreDeparture(error);
        // Written even when another wallet is on screen by now.
        if (departure == wallet::Departure::Left) journal->replaced(former, txid, fee);
        if (!weak) return;
        if (departure == wallet::Departure::Refused) return weak->refused(error);
        const auto done = weak->onLeft;
        if (departure == wallet::Departure::Left) {
            weak->over("Done: this payment now waits with its new fee. The first version stays in History as \u201cReplaced\u201d.", "note-good");
            if (done) done(txid);
        } else {
            weak->over("PGN Core didn't answer in time: the new version may have left. Only one of the two can arrive, so nobody is paid twice. History shows which one.", "note");
            if (done) done({});
        }
    });
}
void WalletSpeedUpDialog::refused(const QString& error, bool samePlan)
{
    stage_ = Stage::Choosing;
    const auto said = plain(error);
    // Refused for its coins: the first version has just entered a block. The wallet tells it, not a guess.
    const QPointer<WalletSpeedUpDialog> weak(this);
    payer_.request("gettransaction", {txid_, true}, [weak, said, samePlan](QJsonValue value, QString fault) {
        if (!weak || weak->stage_ != Stage::Choosing) return;
        const auto why = fault.isEmpty() ? wallet::whyNotFaster(value.toObject()) : QString{};
        if (!why.isEmpty()) return weak->over(why + " Nothing more was sent.", "note");
        weak->say(said + (said.endsWith('.') ? "" : ".") + " Your payment still waits with its first fee.");
        if (samePlan) weak->present(); else weak->check(true); // a new price, and the words stay to be read
    });
}
}
