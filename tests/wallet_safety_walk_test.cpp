// What must never happen with coins and names: paying twice because an answer was lost, paying a look-alike without being
// told, a list of contacts that brings a trap. Played with real clicks and keys; every check is counted, and a failed one
// does not stop the next, so an older version shows all it lacks.
// Usage: pgn-wallet-safety-walk [folder for the pictures]
#include "ui/loading_outline.h"
#include "ui/network_metrics_view.h"
#include "ui/render/horizon_workspace_style.h"
#include "ui/wallet_account_panel.h"
#include "ui/wallet_history_view.h"
#include "ui/wallet_send_page.h"
#include "wallet/payment_journal.h"
#include "wallet/payment_plan.h"
#include "wallet_fake.h"
#include "wallet_human.h"
#include <cstdlib>
#include <new>
#include <QElapsedTimer>
#include <QCheckBox>
#include <QDir>
#include <QFile>
#include <QLockFile>
#include <QMainWindow>
#include <QPlainTextEdit>
#include <QTemporaryDir>
#include <sqlite3.h>
#include <thread>
using namespace human;
using namespace pgn::ui;
using pgn::wallet::AddressBook;
using pgn::wallet::PaymentJournal;

namespace {
int failures = 0;
void check(bool good, const std::string& what)
{
    ++checks;
    if (good) return;
    ++failures;
    std::cout << "LACKS " << what << std::endl;
}
void part(const char* name, const std::function<void()>& play)
{
    if (const auto only = qEnvironmentVariable("PGN_WALK_ONLY"); !only.isEmpty() && !QString(name).contains(only)) return;
    try { play(); } catch (const std::exception& fault) { ++failures; std::cout << "LACKS " << name << ": " << fault.what() << std::endl; }
    for (int i = 0; i < 3 && QApplication::activeModalWidget(); ++i) { QApplication::activeModalWidget()->close(); settle(); }
    std::cout << "PART " << name << " done" << std::endl;
}
QJsonObject exact(const QJsonObject& fields) { return {{"_pgn_atomic", fields}}; }
}

// A computer without memory: the allocation chosen fails, once, as HorizonApplication lets it pass.
static int memoryLeft = -1, memoryAsked = 0;
// Horizon's own requests only. On Windows this operator serves Horizon and not Qt, which has its own; on Linux it would
// serve Qt too, and Qt does not go on after a refusal inside it: the program stopped in Qt's list of events, whatever
// Horizon did (24 Dec 2026, the same on 3badef0c). So Qt is never refused, there either.
#if defined(__linux__)
extern "C" const char __executable_start, etext;
#define PGN_CALLER __builtin_return_address(0)
static bool askedByHorizon(const void* caller) { return caller >= &__executable_start && caller < &etext; }
#else
#define PGN_CALLER nullptr
static bool askedByHorizon(const void*) { return true; }
#endif
void* operator new(std::size_t size)
{
    if (!askedByHorizon(PGN_CALLER)) { if (void* place = std::malloc(size ? size : 1)) return place; throw std::bad_alloc(); }
    ++memoryAsked;
    if (memoryLeft > 0 && --memoryLeft == 0) { memoryLeft = -1; throw std::bad_alloc(); }
    if (void* place = std::malloc(size ? size : 1)) return place;
    throw std::bad_alloc();
}
void operator delete(void* place) noexcept { std::free(place); }
void operator delete(void* place, std::size_t) noexcept { std::free(place); }
int main(int argc, char** argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QTemporaryDir home;
    qputenv("PGN_HORIZON_HOME", home.path().toUtf8());
    QApplication app(argc, argv);
    app.setStyleSheet("QMainWindow,QWidget{background:#010b10;color:#c9eee7;}" + HorizonWorkspaceControlStyle());
    if (argc > 1) { folder = QString::fromLocal8Bit(argv[1]); QDir().mkpath(folder); }
    const auto twinOf = [](const QString& of, quint64 seed) { const auto body = of.mid(6); return address(seed, body.first(3).toLatin1(), body.last(3).toLatin1()); };
    const auto robert = address(1), alex = address(2), stranger = address(4), mine = address(60);
    FakeCore core, second;
    core.spell = [](const QString& address) { return otherSpelling(address); };
    second.name = "Savings";
    core.addresses = {QJsonObject{{"address", mine}, {"label", "Savings"}, {"amount", 0}, {"txids", QJsonArray{}}}};
    QMainWindow window;
    NetworkMetricsHub hub([](int, auto done) { done({}, "no network here"); });
    auto* panel = new WalletAccountPanel(core.request(), [] { return true; }, &hub, true, false, nullptr);
    window.setCentralWidget(panel);
    window.resize(1440, 740);
    window.show();
    window.activateWindow();
    panel->refreshWallet();
    settle();
    auto& book = AddressBook::shared(true);
    auto& journal = PaymentJournal::shared(true);
    const auto dialog = [] { return QApplication::activeModalWidget(); };
    const auto text = [](QWidget& root, const char* name) { return visible(root, name) ? see<QLabel>(root, name)->text() : QString(); };
    const auto field = [](QWidget& root, const char* name) { return see<QLineEdit>(root, name); };
    const auto fill = [&](const QString& to, const QString& amount) {
        tab(window, "Send");
        for (const auto& [name, value] : {std::pair("pgn-wallet-recipient", to), std::pair("pgn-wallet-amount", amount)}) {
            click(window, name);
            press(Qt::Key_A, Qt::ControlModifier);
            QApplication::clipboard()->setText(value);
            press(Qt::Key_V, Qt::ControlModifier);
        }
    };
    const auto review = [&] { press(Qt::Key_Return); until([&] { return dialog() != nullptr; }, 1500, "the review opens"); settle(3300); };
    const auto open = [&] { return see<QPushButton>(*dialog(), "pgn-wallet-review-send")->isEnabled(); };
    const auto refused = [&](const pgn::wallet::Contact& contact) { return !book.save(contact).isEmpty(); };

    check(book.save({"Robert", robert, {}, 0, {}}).isEmpty() && book.save({"Alex", alex, {}, 1, {}}).isEmpty(), "two contacts");

    part("a lost answer, then Pay again", [&] {
        core.sendError = "Core RPC read failed (4): timed out";
        fill(robert, "12.5");
        review();
        click(*dialog(), "pgn-wallet-review-send");
        settle(150);
        check(core.sent.size() == 1 && core.paidTo(0) == QList{std::pair(robert, qint64(125000000000))}, "the address and the amount of the review are the ones sent");
        check(text(window, "pgn-wallet-send-message").contains("may have left"), "a lost answer is said");
        core.sendError.clear();
        click(window, "pgn-pay-again-0");
        settle();
        check(text(window, "pgn-wallet-recipient-state").contains("had no answer"), "the page says that a payment to this address had no answer");
        picture(window, "pay-again-after-lost-answer");
        review();
        check(!open(), "a second payment does not leave without being asked");
        check(!text(*dialog(), "pgn-wallet-review-warning").contains("First payment"), "it is not called a first payment");
        check(text(*dialog(), "pgn-wallet-review-waiting").contains("pay twice") && text(*dialog(), "pgn-wallet-review-waiting").contains("12.5"), "the review says what could be paid twice");
        picture(window, "review-could-pay-twice");
        press(Qt::Key_Escape);
        settle();
        check(core.sent.size() == 1, "nothing left a second time");
        click(window, "pgn-wallet-amount");
        review();
        click(see<QCheckBox>(*dialog(), "pgn-wallet-review-again"));
        check(open(), "whoever looked in History can still pay");
        press(Qt::Key_Escape);
        settle();
    });
    part("the history finds the lost payment", [&] {
        const auto txid = FakeCore::txidOf(core.sent[0][0].toString());
        core.known.append(txid);
        core.entries.prepend(FakeCore::entry("send", -125000000000LL, robert, QDateTime::currentSecsSinceEpoch(), 0, txid));
        core.tip += "+";
        panel->refreshWallet();
        settle(150);
        check(journal.unanswered("core:PGN").isEmpty(), "the payment without an answer is matched with the history");
        check(journal.payment(txid).has_value(), "and takes its transaction");
        check(static_cast<WalletNotice*>(see(window, "pgn-wallet-lost-notice"))->text().contains("did leave"), "the user is told that it left");
        picture(window, "lost-payment-found");
        fill(robert, "12.5");
        review();
        check(open() && !visible(*dialog(), "pgn-wallet-review-waiting"), "paying again is an ordinary payment then");
        press(Qt::Key_Escape);
        settle();
    });
    part("two equal payments are not taken for one", [&] {
        PaymentJournal memory(":memory:");
        const auto now = QDateTime::currentDateTime();
        const auto first = memory.begin({0, {}, "core:PGN", now, {}, {}, {{robert, 5}}}), next = memory.begin({0, {}, "core:PGN", now.addSecs(1), {}, {}, {{robert, 5}}});
        memory.settle(next, QString(64, 'e'));
        check(first && memory.unanswered("core:PGN").size() == 1, "the settled one does not answer for the other");
    });
    part("the answer comes when another wallet is on screen", [&] {
        core.waits = true;
        fill(alex, "2");
        review();
        click(*dialog(), "pgn-wallet-review-send");
        panel->selectProvider(second.request(), [] { return true; }, false);
        settle();
        core.held({}, "Core RPC error (-26): bad-txns");
        settle();
        check(journal.unanswered("core:PGN").isEmpty(), "a payment refused by Core does not stay without an answer");
        panel->selectProvider(core.request(), [] { return true; }, false);
        core.waits = false;
        panel->refreshWallet();
        settle(150);
    });
    part("the field changes while the wallet answers", [&] {
        core.waits = true;
        fill(stranger, "3");
        review();
        click(*dialog(), "pgn-wallet-review-send");
        const bool closed = field(window, "pgn-wallet-recipient")->isReadOnly(); // nothing can be typed meanwhile
        if (!closed) field(window, "pgn-wallet-recipient")->setText(alex);
        core.held(QString(64, 'd'), {});
        core.waits = false;
        settle();
        check(core.paidTo(int(core.sent.size()) - 1) == QList{std::pair(stranger, qint64(30000000000))}, "the reviewed address was paid");
        check(!text(window, "pgn-wallet-send-message").contains("Alex"), "the message does not name somebody else");
        check(closed || field(window, "pgn-wallet-recipient")->text() == alex, "what the user has typed since stays");
        picture(window, "field-changed-while-sending");
    });
    part("the Mining wallet stops in the middle of a payment", [&] {
        FakeMining mining;
        mining.stop = FakeMining::Stop::AfterSending;
        panel->selectProvider(mining.request(), [] { return true; }, true);
        panel->refreshWallet();
        settle(150);
        fill(address(70), "7");
        review();
        click(*dialog(), "pgn-wallet-review-send");
        settle();
        check(mining.paid.size() == 1 && journal.unanswered("mining").size() == 1, "the payment is kept: it may have been signed");
        check(text(window, "pgn-wallet-send-message").contains("may still have left"), "and the user is told so");
        picture(window, "mining-wallet-interrupted");
        mining.stop = FakeMining::Stop::None;
        mining.changes = 9;
        fill(address(71), "7");
        review();
        click(*dialog(), "pgn-wallet-review-send");
        settle();
        check(journal.unanswered("mining").size() == 1 && !text(window, "pgn-wallet-send-message").contains("may still"), "a refusal stays a refusal");
        panel->selectProvider(core.request(), [] { return true; }, false);
        panel->refreshWallet();
        settle(150);
    });
    const auto send = [&](const QString& to, const QString& amount) { fill(to, amount); review(); click(*dialog(), "pgn-wallet-review-send"); settle(120); };
    const auto message = [&] { return text(window, "pgn-wallet-send-message"); };
    const auto above = [&] { return visible(window, "pgn-wallet-history-unanswered") ? static_cast<WalletNotice*>(see(window, "pgn-wallet-history-unanswered"))->text() : QString(); };
    const auto act = [&] { click(*see(window, "pgn-wallet-history-unanswered"), "pgn-wallet-notice-act"); settle(120); };
    static_cast<WalletSendPage*>(panel->findChild<QWidget*>("pgn-wallet-send-page"))->secondLookMs = 30;
    part("nothing leaves without being written down", [&] {
        sqlite3* other = nullptr;
        check(sqlite3_open(journal.file().toUtf8().constData(), &other) == SQLITE_OK, "another program opens the list of payments");
        const auto hold = [&](const char* order) { return sqlite3_exec(other, order, nullptr, nullptr, nullptr) == SQLITE_OK; };
        const auto before = core.sent.size();
        fill(address(110), "1");
        review();
        const auto known = journal.payments("core:PGN", 50).size(), asked = journal.addresses().size();
        const auto leaves = journal.begin({0, {}, "core:other", QDateTime::currentDateTime(), {}, {}, {{robert, 5}}}), refused = journal.begin({0, {}, "core:other", QDateTime::currentDateTime(), {}, {}, {{robert, 6}}});
        check(journal.payments("core:other", 5).size() == 2, "two payments leave");
        check(hold("BEGIN EXCLUSIVE"), "and holds it");
        QElapsedTimer held;
        held.start();
        check(known > 0 && journal.payments("core:PGN", 50).size() == known && journal.addresses().size() == asked && !journal.readable(), "what was read last stays");
        check(held.elapsed() < 400, "and no reading waits (" + std::to_string(held.elapsed()) + " ms)");
        held.start();
        click(*dialog(), "pgn-wallet-review-send");
        check(held.elapsed() < 2500, "a payment waits once, briefly (" + std::to_string(held.elapsed()) + " ms)");
        settle(1500);
        check(core.sent.size() == before && message().contains("could not") && message().contains("Nothing was sent"), "PGN Core: a payment that cannot be written down does not leave, and it is said");
        held.start();
        for (const char* page : {"History", "Contacts", "Receive", "Balances", "Send"}) { tab(window, page); panel->refreshWallet(); settle(20); }
        check(held.elapsed() < 4000, "five pages opened while the file is held (" + std::to_string(held.elapsed()) + " ms)");
        check(!journal.settle(leaves, QString(64, '7')), "the answer of a payment can't be written either");
        journal.drop(refused);
        check(journal.unanswered("core:other").isEmpty() && journal.payments("core:other", 5).size() == 1 && journal.payments("core:other", 5).first().txid == QString(64, '7'), "but neither is said to have had no answer");
        check(hold("ROLLBACK"), "the file is free again");
        journal.writeOwed();
        check(journal.unanswered("core:other").isEmpty() && journal.payment(QString(64, '7')) && journal.payment(QString(64, '7'))->id == leaves && !journal.payment(QString(64, '7'))->guessed, "and what became of these two payments is written then, not forgotten");
        hold("DELETE FROM payment WHERE wallet='core:other'");
        check(journal.readable() && journal.payments("core:PGN", 50).size() == known, "and read again");
        check(hold("INSERT INTO payment(txid,wallet,at) VALUES('" "77" "','core:other',1)") && journal.payments("core:other", 5).size() == 1, "what another program writes is seen");
        hold("DELETE FROM payment WHERE wallet='core:other'");
        check(field(window, "pgn-wallet-recipient")->text() == address(110), "the form is kept");
        picture(window, "not-written-not-sent");
        FakeMining mining;
        panel->selectProvider(mining.request(), [] { return true; }, true);
        panel->refreshWallet();
        settle(150);
        fill(address(110), "1");
        review();
        hold("BEGIN EXCLUSIVE");
        click(*dialog(), "pgn-wallet-review-send");
        settle(1500);
        check(mining.paid.isEmpty() && message().contains("Nothing was sent"), "Mining wallet: the same");
        hold("ROLLBACK");
        sqlite3_close(other);
        send(address(110), "1");
        check(mining.paid.size() == 1 && message().startsWith("Payment sent"), "once the file is free, the payment leaves");
        panel->selectProvider(core.request(), [] { return true; }, false);
        panel->refreshWallet();
        settle(150);
    });
    part("a damaged list of payments", [&] {
        const auto file = home.path() + "/damaged/payments.sqlite";
        QDir().mkpath(QFileInfo(file).path());
        QDir().mkpath(file); // stands for a file that cannot be opened for a moment
        PaymentJournal broken(file);
        check(!broken.ready() && !broken.damaged() && !broken.reopen(), "a file that does not open is not called damaged");
        QDir().rmdir(file);
        check(broken.reopen(), "and is opened as soon as it can be");
        QFile bad(home.path() + "/damaged/bad.sqlite");
        const QByteArray words = QByteArray("these are not payments ").repeated(400);
        if (!bad.open(QIODevice::WriteOnly) || bad.write(words) < 0) throw std::runtime_error("file");
        bad.close();
        PaymentJournal damaged(bad.fileName());
        check(!damaged.ready() && damaged.damaged() && !damaged.begin({0, {}, "core:PGN", QDateTime::currentDateTime(), {}, {}, {{robert, 5}}}), "nothing is written in a damaged file");
        QMainWindow small;
        auto* page = new WalletSendPage(book, damaged, "tPGN", true);
        small.setCentralWidget(page);
        small.resize(1200, 640);
        small.show();
        small.activateWindow();
        page->setWallet({core.request(), "core:PGN", "PGN Core wallet", false, false, false});
        page->setAvailable(core.trusted);
        const auto before = core.sent.size();
        page->payTo(robert, 10000000000LL);
        settle(500);
        press(Qt::Key_Return);
        settle(300);
        auto* notice = static_cast<WalletNotice*>(see(small, "pgn-wallet-lost-notice"));
        check(!dialog() && core.sent.size() == before && notice->text().contains("damaged"), "no payment leaves, and the reason is said");
        picture(small, "damaged-list");
        click(*notice, "pgn-wallet-notice-act");
        settle();
        const auto kept = QFileInfo(bad).dir().entryList({"bad.sqlite.unreadable-*"});
        QFile aside(kept.isEmpty() ? QString("none") : QFileInfo(bad).dir().filePath(kept.first()));
        check(kept.size() == 1 && aside.open(QIODevice::ReadOnly) && aside.readAll() == words, "one click starts a new list, and the damaged file is kept whole");
        click(small, "pgn-wallet-amount");
        press(Qt::Key_Return);
        until([&] { return dialog() != nullptr; }, 2000, "payments are possible again");
        press(Qt::Key_Escape);
        settle();
        small.hide();
        window.activateWindow();
        settle();
    });
    part("what each failure means", [&] {
        using enum pgn::wallet::Departure;
        using pgn::wallet::coreDeparture, pgn::wallet::miningDeparture;
        for (const auto* lost : {"Core RPC error envelope invalid", "Core RPC error (-1): Wallet db error, transaction commit failed", "Core RPC error (-4): any", "Core RPC error (-32603): any", "Core RPC returned invalid JSON", "Core RPC read failed (4): timed out"})
            check(coreDeparture(lost) == Unknown, std::string("may have left: ") + lost);
        for (const auto* no : {"Core RPC error (-26): min relay fee not met", "Core RPC error (-25): bad-txns-inputs-missingorspent", "Core RPC error (-28): Loading"}) check(coreDeparture(no) == Refused, std::string("refused: ") + no);
        for (const auto* own : {pgn::wallet::refusal::NotReady, pgn::wallet::refusal::Selecting, pgn::wallet::refusal::Busy, pgn::wallet::refusal::NoCookie})
            check(coreDeparture(own) == Refused, std::string("Horizon stopped it before Core was asked: ") + own);
        check(coreDeparture("Displayed wallet changed; result discarded") == Unknown, "the wallet changed after Core was asked: nobody knows");
        check(coreDeparture("Core RPC error (-27): Transaction outputs already in utxo set") == Left, "already in a block: it left");
        check(miningDeparture(FakeMining::holds(false), "any sentence, in any language") == Refused && miningDeparture(FakeMining::holds(true), "any sentence, in any language") == Saved && miningDeparture({}, "any") == Unknown,
              "the Mining wallet: what it holds decides, not its sentence");
        check(miningDeparture(FakeMining::holds(true), "Retry the saved payment before creating another.") == Refused, "a payment refused because an older one is saved is not that one");
        core.sendError = "Core RPC error envelope invalid";
        send(address(111), "1");
        check(message().contains("may have left") && journal.unanswered("core:PGN").size() == 1, "an answer that could not be read is never called a refusal");
        core.sendError.clear();
        for (const auto& one : journal.unanswered("core:PGN")) journal.drop(one.id);
        core.tip += "+";
        panel->refreshWallet();
        settle(150);
    });
    part("a payment that never left has an end", [&] {
        tab(window, "History");
        const auto old = QDateTime::currentDateTime().addSecs(-900);
        const auto lost = journal.begin({0, {}, "core:PGN", old, 15300, "for the bread", {{robert, 20000000000LL}}}); // without its number, as before Beta 145
        core.tip += "+";
        panel->refreshWallet();
        settle(150);
        check(above().contains("Robert") && above().contains("had no answer"), "History shows the payment that had no answer");
        picture(window, "history-unanswered");
        core.reachable = false;
        act();
        check(!above().contains("never left") && !journal.unanswered("core:PGN").isEmpty(), "Core does not answer: the warning stays");
        core.reachable = true;
        act();
        check(above().contains("never left") && journal.unanswered("core:PGN").isEmpty(), "Core has nothing: the user can end it");
        picture(window, "history-never-left");
        act();
        check(visible(window, "pgn-wallet-recipient") && field(window, "pgn-wallet-recipient")->text() == robert && field(window, "pgn-wallet-amount")->text() == "2", "and one click fills the form again");
        check(lost != 0, "it had been written down");
        // Known to Core: it cannot be ended.
        const auto txid = QString(64, '9');
        core.known.append(txid);
        core.silence = "gettransaction"; // Horizon has not had the time to look
        journal.begin({0, {}, "core:PGN", old, 15300, {}, {{robert, 30000000000LL}}, txid});
        tab(window, "History");
        core.tip += "+";
        panel->refreshWallet();
        settle(150);
        core.silence.clear();
        act();
        check(above().contains("did leave") && journal.payment(txid).has_value(), "a payment Core knows is found, not ended");
        const auto looked = [&](const QDateTime& at, const QString& number) {
            core.silence = "gettransaction";
            const auto id = journal.begin({0, {}, "core:PGN", at, 15300, {}, {{robert, 40000000000LL}}, number});
            core.tip += "+";
            panel->refreshWallet();
            settle(150);
            core.silence.clear();
            act();
            return id;
        };
        const auto fresh = looked(QDateTime::currentDateTime().addSecs(-120), QString(64, '3'));
        check(above().contains("Horizon can tell from") && journal.unanswered("core:PGN").size() == 1, "two minutes after, a busy node may still take it: nothing is ended");
        journal.drop(fresh);
        core.inMempool = QString(64, '4');
        looked(old, core.inMempool);
        check(above().contains("did leave") && journal.payment(core.inMempool).has_value(), "the node holds it, though its wallet doesn't know it: it left");
        core.known.append(QString(64, '5'));
        core.forgets = 1;
        looked(old, QString(64, '5'));
        check(above().contains("did leave") && journal.payment(QString(64, '5')).has_value(), "one answer is not enough to say that it never left");

        FakeMining mining;
        panel->selectProvider(mining.request(), [] { return true; }, true);
        for (const auto& one : journal.unanswered("mining")) journal.drop(one.id);
        mining.stop = FakeMining::Stop::AfterSending;
        send(robert, "4");
        mining.stop = FakeMining::Stop::None;
        tab(window, "History");
        panel->refreshWallet();
        settle(150);
        act();
        check(above().contains("waits for its block") && journal.unanswered("mining").size() == 1, "Mining wallet: a payment that may be this one is never ended");
        picture(window, "history-mining-waits");
        auto confirmed = FakeCore::entry("send", -40000000000LL - FakeMining::feeOf(1), {}, QDateTime::currentSecsSinceEpoch() - 600, 1, mining.last); // the hour of the block, ten minutes early
        mining.entries = {confirmed};
        panel->refreshWallet();
        settle(150);
        check(journal.unanswered("mining").isEmpty() && journal.payment(mining.last).has_value() && above().isEmpty(), "its block arrives, by a computer whose clock is late: it is found");
        send(robert, "1"); // answered: the wallet named it
        mining.stop = FakeMining::Stop::BeforeSigning;
        send(robert, "6");
        tab(window, "History");
        panel->refreshWallet();
        settle(150);
        act();
        check(above().contains("Horizon can tell from") && journal.unanswered("mining").size() == 1, "Mining wallet: a moment after, its program may still be signing it");
        auto* sending = static_cast<WalletSendPage*>(window.findChild<QWidget*>("pgn-wallet-send-page"));
        const int patience = std::exchange(sending->lostAfterSeconds, 0);
        act();
        sending->lostAfterSeconds = patience;
        check(above().contains("never left") && journal.unanswered("mining").isEmpty(), "Mining wallet: what it keeps is older, so this one was never signed");
        // What it keeps was paid three days ago, before Horizon wrote payments down: only the wallet's history knows it.
        const auto former = std::exchange(mining.last, QString(64, 'c'));
        mining.entries.append(FakeCore::entry("send", -90000000000LL, {}, QDateTime::currentDateTime().addDays(-3).toSecsSinceEpoch(), 400, mining.last));
        const auto unsigned_ = journal.begin({0, {}, "mining", QDateTime::currentDateTime().addSecs(-1800), {}, {}, {{robert, 30000000000LL}}});
        panel->refreshWallet();
        settle(150);
        act();
        check(unsigned_ && above().contains("never left") && journal.unanswered("mining").isEmpty(), "Mining wallet: an old payment known by its history alone proves it too");
        mining.last = former;
        panel->selectProvider(core.request(), [] { return true; }, false);
        panel->refreshWallet();
        settle(150);
        // The proof fails when a later payment took the only place.
        PaymentJournal memory(":memory:");
        const auto first = memory.begin({0, {}, "mining", old, {}, {}, {{robert, 5}}}), later = memory.begin({0, {}, "mining", old.addSecs(60), {}, {}, {{robert, 5}}});
        memory.settle(later, mining.last);
        auto fate = pgn::wallet::Fate::Never;
        pgn::wallet::askMiningFate(mining.request(), memory, memory.unanswered("mining").first(), {}, 0, [&](auto told, QString, QString) { fate = told; });
        check(first && fate == pgn::wallet::Fate::Unknown, "a later payment hides an older one: nothing is proved, nothing is ended");
        const auto oldest = memory.begin({0, {}, "mining", old.addDays(-20), {}, {}, {{robert, 5}}}), last = memory.begin({0, {}, "mining", old, {}, {}, {{robert, 5}}});
        memory.drop(first);
        memory.settle(later, QString(64, 'e'));
        memory.settle(last, mining.last);
        pgn::wallet::askMiningFate(mining.request(), memory, memory.unanswered("mining").first(), {}, 0, [&](auto told, QString, QString) { fate = told; });
        check(oldest && fate == pgn::wallet::Fate::Unprovable, "three weeks later it can be let go, and nobody is told that it did not leave");
    });
    part("two lost payments of the same amount", [&] {
        FakeMining mining;
        panel->selectProvider(mining.request(), [] { return true; }, true);
        for (const auto& one : journal.unanswered("mining")) journal.drop(one.id);
        mining.stop = FakeMining::Stop::BeforeSigning; // Horizon stops after writing it down: nothing is signed
        send(robert, "5");
        mining.stop = FakeMining::Stop::AfterSending; // this one leaves, and its answer is lost
        send(alex, "5");
        mining.stop = FakeMining::Stop::None;
        check(journal.unanswered("mining").size() == 2 && mining.paid.size() == 1, "two payments without an answer, one of them left");
        mining.entries = {FakeCore::entry("send", -50000000000LL - FakeMining::feeOf(1), {}, QDateTime::currentSecsSinceEpoch(), 1, mining.last)};
        tab(window, "History");
        panel->refreshWallet();
        settle(150);
        check(journal.unanswered("mining").size() == 2 && !journal.payment(mining.last), "the block gives the transaction to neither");
        check(above().contains("nothing tells which one left"), "and the user is told so");
        picture(window, "history-two-alike");
        act();
        check(!above().contains("never left") && journal.unanswered("mining").size() == 2, "nobody is told that a payment never left, so nobody is paid twice");
        for (const auto& one : journal.unanswered("mining")) {
            auto fate = pgn::wallet::Fate::Never;
            pgn::wallet::askMiningFate(mining.request(), journal, one, {{mining.last, {}, -50000000000LL - FakeMining::feeOf(1), QDateTime::currentSecsSinceEpoch() - 1800}}, 0, [&](auto told, QString, QString) { fate = told; });
            check(fate == pgn::wallet::Fate::Unknown, "neither of the two is called never left, even with a block that says half an hour earlier");
        }
        const auto waiting = journal.unanswered("mining");
        PaymentJournal memory(":memory:");
        const auto now = QDateTime::currentDateTime();
        const auto older = memory.begin({0, {}, "mining", now, {}, {}, {{robert, 5}}}), newer = memory.begin({0, {}, "mining", now, {}, {}, {{alex, 5}}});
        memory.settle(older, mining.last, true);
        auto fate = pgn::wallet::Fate::Never;
        pgn::wallet::askMiningFate(mining.request(), memory, memory.unanswered("mining").first(), {}, 0, [&](auto told, QString, QString) { fate = told; });
        check(newer && fate == pgn::wallet::Fate::Unknown, "a transaction matched by likeness is no proof for another payment");
        memory.settle(newer, mining.last);
        check(memory.unanswered("mining").size() == 1 && memory.unanswered("mining").first().id == older && memory.payment(mining.last)->id == newer, "the wallet's own word takes back what was guessed");
        memory.drop(newer);
        check(memory.payment(mining.last).has_value(), "a payment that left is never erased");
        memory.settle(older, QString(64, '9'), true);
        memory.drop(older);
        check(!memory.payment(QString(64, '9')) && memory.unanswered("mining").isEmpty(), "one that never left is erased, even when a likeness had given it a transaction");
        // Two that left, two transactions: nothing is in doubt any more.
        PaymentJournal both(":memory:");
        both.begin({0, {}, "mining", now, {}, {}, {{robert, 5}}});
        both.begin({0, {}, "mining", now, {}, {}, {{alex, 5}}});
        const auto seconds = now.toSecsSinceEpoch();
        check(both.reconcile("mining", {{QString(64, 'a'), {}, -5, seconds}}) == 0 && both.reconcile("mining", {{QString(64, 'a'), {}, -5, seconds}, {QString(64, 'b'), {}, -5, seconds + 9}}) == 2, "with as many transactions as payments, both are found");
        for (const auto& one : waiting) journal.drop(one.id);
        const auto alone = journal.begin({0, {}, "mining", QDateTime::currentDateTime(), {}, {}, {{robert, 70000000000LL}}});
        mining.entries.append(FakeCore::entry("send", -70000000000LL, {}, QDateTime::currentSecsSinceEpoch(), 1, QString(64, '8')));
        panel->refreshWallet();
        settle(150);
        tab(window, "Send"); // where it is said
        const auto told = static_cast<WalletNotice*>(see(window, "pgn-wallet-lost-notice"))->text();
        check(told.contains("probably left") && !told.contains("did leave") && journal.payment(QString(64, '8'))->id == alone, "a payment matched by its amount is said to have probably left, no more");
        const auto line = [&] { auto* table = see<QTableWidget>(window, "pgn-wallet-transactions"); for (int i = 0; i < table->rowCount(); ++i) if (table->item(i, 0)->data(pgn::ui::HistoryEntry).toJsonObject().value("txid") == QString(64, '8')) { table->selectRow(i); return table->item(i, 2)->text(); } return QString(); };
        tab(window, "History");
        check(line().startsWith("Probably Robert") && !visible(window, "pgn-wallet-entry-proof") && see<QLabel>(window, "pgn-wallet-entry-name")->text().startsWith("Probably to"), "its recipient is said to be probable, and there is no proof to copy");
        picture(window, "history-probable");
        journal.settle(alone, QString(64, '8'));
        mining.entries.append(FakeCore::entry("receive", 10000000000LL, robert, 1794060475, 90, QString(64, '6')));
        panel->refreshWallet();
        settle(150);
        check(line().startsWith("Robert") && visible(window, "pgn-wallet-entry-proof"), "once the wallet names it, it is certain");
        panel->selectProvider(core.request(), [] { return true; }, false);
        panel->refreshWallet();
        settle(150);
    });
    part("a name that looks like HTML", [&] {
        const auto odd = address(120);
        check(book.save({"<b>Bo</b><img src=x>", odd, "<i>note</i>", 0, {}}).isEmpty(), "such a name can be kept");
        fill(odd, "1");
        tab(window, "Contacts");
        settle(60);
        tab(window, "Send");
        int raw = 0, shown = 0;
        const auto look = [&](const QString& tip) { raw += tip.contains("<b>Bo") || tip.contains("<i>note"); shown += tip.contains("&lt;b&gt;Bo"); };
        for (auto* one : window.findChildren<QWidget*>()) look(one->toolTip());
        for (auto* table : window.findChildren<QTableWidget*>()) for (int row = 0; row < table->rowCount(); ++row) for (int column = 0; column < table->columnCount(); ++column) if (auto* item = table->item(row, column)) look(item->toolTip());
        check(raw == 0 && shown >= 2, "every tooltip shows it as it is written (" + std::to_string(raw) + " raw, " + std::to_string(shown) + " right)");
        book.remove(odd);
        fill(robert, "1");
    });
    part("no memory left while a payment is answered", [&] {
        FakeMining mining;
        auto* page = static_cast<WalletSendPage*>(panel->findChild<QWidget*>("pgn-wallet-send-page"));
        const auto patience = page->unheardMs;
        for (const auto* what : {"PGN Core", "PGN Core, no answer", "PGN Core, refused", "Mining"}) {
            const bool light = QString(what) == "Mining", unknown = QString(what).endsWith("no answer"), refused = QString(what).endsWith("refused");
            const char* const leaving = light ? "commitPayment" : "sendrawtransaction";
            // How many times the answer asks for memory is counted first; then each of them fails in its turn. An ordinary
            // run takes twelve of them, spread; PGN_WALK_EVERY takes them all (some minutes).
            int cut = 0, wrong = 0, places = 0, tried = 0;
            const bool every = qEnvironmentVariableIsSet("PGN_WALK_EVERY");
            bool thrown = false, unheard = false;
            const auto real = light ? mining.request() : core.request();
            panel->selectProvider([&, real](const QString& method, const QJsonArray& args, auto done) {
                if (method != leaving) return real(method, args, done);
                real(method, args, [&, done](QJsonValue value, QString error) {
                    if (unknown) error = "Core RPC read failed (4): timed out";
                    if (refused) error = "Core RPC error (-26): min relay fee not met";
                    if (unheard) { thrown = true; return; }
                    memoryLeft = cut ? cut : -1;
                    memoryAsked = 0;
                    try { done(value, error); } catch (const std::bad_alloc&) { thrown = true; }
                    memoryLeft = -1;
                    if (!cut) places = memoryAsked;
                });
            }, [] { return true; }, light);
            panel->refreshWallet();
            settle(100);
            const auto left = [&] { return light ? qsizetype(mining.paid.size()) : qsizetype(core.sent.size()); };
            for (cut = 0; cut <= places; cut += !cut || every ? 1 : std::max(1, places / 12)) {
                thrown = false;
                unheard = false;
                const auto before = left();
                const auto waiting = journal.unanswered(light ? "mining" : "core:PGN").size(), written = journal.payments(light ? "mining" : "core:PGN", 5000).size();
                send(robert, "0.05");
                const bool full = !field(window, "pgn-wallet-amount")->text().isEmpty() && see<QPushButton>(window, "pgn-wallet-review-payment")->isEnabled();
                panel->refreshWallet();
                settle(40);
                const bool again = !field(window, "pgn-wallet-amount")->text().isEmpty(), told = !message().isEmpty() || visible(window, "pgn-wallet-lost-notice");
                const bool kept = journal.payments(light ? "mining" : "core:PGN", 5000).size() + journal.unanswered(light ? "mining" : "core:PGN").size() > written + waiting;
                // A payment refused may stay in the form: nothing left.
                if (left() != before + 1 || (!refused && (full || again || !kept)) || !told) { ++wrong; std::cout << what << " cut " << cut << ": left " << left() - before << " full " << full << " again " << again << " kept " << kept << " told " << told << " [" << message().toStdString() << "]\n"; }
                tried += thrown;
                for (const auto& one : journal.unanswered(light ? "mining" : "core:PGN")) journal.drop(one.id); // else the next review asks twice before paying Robert again
                if (cut == 1) picture(window, QString("memory-%1").arg(QString(what).remove(' ').remove(',')));
                fill({}, {});
            }
            // And the answer that never comes at all.
            unheard = true;
            const auto before = left();
            fill({}, {});
            send(robert, "0.05");
            check(see<QPushButton>(window, "pgn-wallet-review-payment")->text().startsWith("Sending") && !see<QPushButton>(window, "pgn-wallet-review-payment")->isEnabled(), "an answer is waited for");
            page->unheardMs = 0;
            panel->refreshWallet();
            settle(60);
            check(left() == before + 1 && field(window, "pgn-wallet-amount")->text().isEmpty() && (message().contains("may") || visible(window, "pgn-wallet-lost-notice")), "and not for ever: the payment is said to be in doubt, the form is empty");
            page->unheardMs = patience;
            unheard = false;
            for (const auto& one : journal.unanswered(light ? "mining" : "core:PGN")) journal.drop(one.id);
            check(places > 5 && tried > 5 && !wrong, std::string(what) + ": cut at " + std::to_string(tried) + " of " + std::to_string(places) + " places, the payment left once, is written down, is told, and the form can't send it again (" + std::to_string(wrong) + " wrong)");
        }
        page->unheardMs = patience;
        for (const auto* key : {"mining", "core:PGN"}) for (const auto& one : journal.unanswered(key)) journal.drop(one.id);
        panel->selectProvider(core.request(), [] { return true; }, false);
        panel->refreshWallet();
        settle(150);
    });
    part("Retry keeps the form closed", [&] {
        FakeMining mining;
        std::function<void()> late;
        int cut = -1;
        const auto real = mining.request();
        panel->selectProvider([&](const QString& method, const QJsonArray& args, auto done) {
            if (method != "retryPayment") return real(method, args, done);
            real(method, args, [&, done](QJsonValue value, QString error) {
                late = [&, done, value, error] { memoryLeft = cut; try { done(value, error); } catch (const std::bad_alloc&) {} memoryLeft = -1; };
            });
        }, [] { return true; }, true);
        for (const int place : {-1, 1, 20, 60, 150, 300}) {
            for (const auto& one : journal.unanswered("mining")) journal.drop(one.id);
            mining.silent = true;
            panel->refreshWallet();
            settle(100);
            send(robert, "0.2");
            mining.silent = false;
            panel->refreshWallet();
            settle(100);
            fill(alex, "0.3");
            settle(200);
            click(window, "pgn-wallet-retry");
            settle();
            const auto paid = mining.paid.size();
            auto* button = see<QPushButton>(window, "pgn-wallet-review-payment");
            const bool closed = !button->isEnabled() && field(window, "pgn-wallet-amount")->isReadOnly();
            check(closed, "while Retry waits for its answer, no other payment can be reviewed");
            if (!closed) { // what happens without that lock: the review of a payment whose plan is taken away
                button->click();
                settle(100);
                late();
                settle();
                until([&] { return dialog() && see<QPushButton>(*dialog(), "pgn-wallet-review-send")->isEnabled(); }, 6000, "the review can be accepted");
                click(*dialog(), "pgn-wallet-review-send");
                settle(100);
                check(mining.paid.size() == paid && message().contains("Review it again"), "a payment that changed under its review does not leave");
                break;
            }
            cut = place;
            late();
            panel->refreshWallet();
            settle(100);
            check(mining.paid.size() == paid && field(window, "pgn-wallet-amount")->text().isEmpty() && !field(window, "pgn-wallet-amount")->isReadOnly() && (!message().isEmpty() || visible(window, "pgn-wallet-lost-notice")),
                  "the answer cut at place " + std::to_string(place) + ": the form is empty and open again, and the payment is told [" + message().toStdString() + "]");
        }
        for (const auto& one : journal.unanswered("mining")) journal.drop(one.id);
        // Max, then a contact clicked.
        fill(alex, {});
        click(window, "pgn-wallet-max");
        settle(200);
        check(!field(window, "pgn-wallet-amount")->text().isEmpty(), "Max is there");
        click(window, "pgn-payee-0");
        settle(100);
        check(field(window, "pgn-wallet-amount")->text().isEmpty() && !see<QPushButton>(window, "pgn-wallet-max")->isChecked(), "a contact clicked after Max does not take the whole balance");
        fill({}, {});
        panel->selectProvider(core.request(), [] { return true; }, false);
        panel->refreshWallet();
        settle(150);
    });
    part("Retry pressed again", [&] {
        FakeMining mining;
        mining.silent = true;
        panel->selectProvider(mining.request(), [] { return true; }, true);
        panel->refreshWallet();
        settle(150);
        send(robert, "1");
        panel->refreshWallet();
        settle(120);
        mining.silent = false;
        click(window, "pgn-wallet-retry");
        settle();
        const auto txid = mining.last;
        check(journal.payment(txid).has_value() && journal.unanswered("mining").isEmpty(), "Retry finds its payment");
        const auto other = journal.begin({0, {}, "mining", QDateTime::currentDateTime(), 4000, {}, {{alex, 7}}});
        mining.saved = true; // the button is still there
        panel->refreshWallet();
        settle(120);
        click(window, "pgn-wallet-retry");
        settle();
        const auto waiting = journal.unanswered("mining");
        check(waiting.size() == 1 && waiting.first().id == other, "a second press does not take another payment for the one already known");
        journal.drop(other);
        panel->selectProvider(core.request(), [] { return true; }, false);
        panel->refreshWallet();
        settle(150);
    });
    part("the hour of another computer", [&] {
        PaymentJournal memory(":memory:");
        const auto now = QDateTime::currentSecsSinceEpoch();
        memory.begin({0, {}, "mining", QDateTime::fromSecsSinceEpoch(now), 10, {}, {{robert, 500}}});
        check(!memory.reconcile("mining", {{QString(64, 'a'), {}, -510, now - 3 * 3600}}), "a payment of three hours before is another one");
        check(memory.reconcile("mining", {{QString(64, 'a'), {}, -510, now - 3600}, {QString(64, 'b'), {}, -510, now + 60}}) == 1 && memory.payment(QString(64, 'b')), "one that comes after is preferred");
        memory.begin({0, {}, "mining", QDateTime::fromSecsSinceEpoch(now), 10, {}, {{robert, 500}}});
        check(memory.reconcile("mining", {{QString(64, 'c'), {}, -510, now - 3600}}) == 1, "a block stamped an hour early is recognised");
    });
    part("many addresses paid", [&] {
        PaymentJournal memory(":memory:");
        for (int i = 0; i < 40; ++i) {
            QList<pgn::wallet::PaymentOutput> outputs;
            for (int k = 0; k < 100; ++k) outputs.append({address(60000 + i * 100 + k), 5});
            memory.begin({0, {}, "core:PGN", QDateTime::currentDateTime(), {}, {}, outputs});
        }
        AddressBook alone(home.path() + "/alone.json", true);
        alone.alsoCompare(&window, [&] { QList<AddressBook::Likeness> known; for (const auto& one : memory.addresses()) known.append({"one you have paid", one}); return known; });
        alone.likeness(address(1));
        QElapsedTimer clock;
        clock.start();
        for (int i = 0; i < 50; ++i) alone.likeness(address(1));
        std::cout << "COMPARED with 4000 addresses in " << clock.elapsed() / 50. << " ms for each key" << std::endl;
        check(clock.elapsed() < 50 * 16, "comparing at each key takes less than a picture");
        check(bool(alone.likeness(twinOf(address(60000), 5))), "the look-alike is still found");
        memory.begin({0, {}, "core:PGN", QDateTime::currentDateTime(), {}, {}, {{address(70000), 5}}});
        check(bool(alone.likeness(twinOf(address(70000), 5))), "an address paid a moment ago too");
    });
    part("look-alikes of an address paid and of one's own", [&] {
        for (const auto& [of, what] : {std::pair(stranger, "of an address already paid"), std::pair(mine, "of one's own address")}) {
            fill(twinOf(of, 80), "1");
            check(text(window, "pgn-wallet-recipient-state").contains("starts and ends like"), std::string("the look-alike ") + what + " is said");
            review();
            check(!open() && visible(*dialog(), "pgn-wallet-review-compared"), std::string("and must be compared, ") + what);
            if (of == stranger) picture(window, "review-like-a-paid-address");
            press(Qt::Key_Escape);
            settle();
        }
    });
    part("a contact edited with a look-alike", [&] {
        tab(window, "Contacts");
        click(window, "pgn-contacts-search");
        type("Robert");
        press(Qt::Key_Down);
        press(Qt::Key_F2);
        until([&] { return dialog() != nullptr; }, 1000, "the contact opens");
        auto* line = field(*dialog(), "pgn-contact-address");
        click(line);
        press(Qt::Key_A, Qt::ControlModifier);
        QApplication::clipboard()->setText(twinOf(robert, 77));
        press(Qt::Key_V, Qt::ControlModifier);
        check(visible(*dialog(), "pgn-contact-warning"), "an address that only looks like the former one is said");
        picture(window, "edit-with-look-alike");
        click(*dialog(), "pgn-contact-cancel");
        click(window, "pgn-contacts-search");
        press(Qt::Key_A, Qt::ControlModifier);
        press(Qt::Key_Delete);
    });
    part("a list that brings traps", [&] {
        const auto file = home.path() + "/list.csv";
        {
            QFile csv(file);
            if (!csv.open(QIODevice::WriteOnly)) throw std::runtime_error("list");
            csv.write(("name,address\r\nRobert new," + twinOf(robert, 78) + "\r\n" + QString::fromUtf8("Rоbert") + "," + address(90) + "\r\nMarie," + address(91) + "\r\n" + address(92) + "," + address(93) + "\r\n").toUtf8());
        }
        auto* page = static_cast<WalletContactsPage*>(panel->findChild<QWidget*>("pgn-wallet-contacts-page"));
        page->chooseFile = [file](bool) { return file; };
        click(window, "pgn-contacts-import");
        until([&] { return dialog() != nullptr; }, 2000, "the import is shown");
        picture(window, "import-with-traps");
        check(visible(*dialog(), "pgn-contacts-import-list") && see<QPlainTextEdit>(*dialog(), "pgn-contacts-import-list")->toPlainText().contains(twinOf(robert, 78)), "each address to add is shown whole");
        check(text(*dialog(), "pgn-contacts-import-careful").contains("Robert new"), "the look-alike of Robert is said");
        check(text(*dialog(), "pgn-contacts-import-careful").contains("looks like Robert"), "the name written with a Cyrillic letter is said");
        check(text(*dialog(), "pgn-contacts-import-refused").contains("name is an address"), "a name that is an address is left out");
        press(Qt::Key_Escape);
    });
    part("names that pass for another", [&] {
        check(refused({QString::fromUtf8("Ｒｏｂｅｒｔ"), address(94), {}, 0, {}}), "full-width letters are the same name");
        check(refused({QString("Rob") + QChar(0x200d) + "ert", address(94), {}, 0, {}}), "a hidden joiner is the same name");
        check(refused({QString("Robert") + QChar(0x3164), address(94), {}, 0, {}}), "a sign drawn as nothing is the same name");
        check(refused({robert, address(94), {}, 0, {}}), "an address is not a name");
        const auto family = QString::fromUtf8("👨‍👩‍👧");
        check(book.save({family, address(95), {}, 0, {}}).isEmpty() && book.nameOf(address(95)) == family, "an emoji made of several parts stays whole");
        check(book.save({QString::fromUtf8("Дмитрий"), address(96), {}, 0, {}}).isEmpty(), "a name in another alphabet is welcome");
    });
    part("a large list", [&] {
        QByteArray list("name,address\r\n");
        for (int i = 0; i < 9900; ++i) list += "Miner " + QByteArray::number(i) + "," + address(20000 + i).toLatin1() + "\r\n";
        QElapsedTimer clock;
        clock.start();
        const auto found = book.readImport(list);
        std::cout << "READ 9900 contacts in " << clock.elapsed() << " ms" << std::endl;
        check(found.fresh.size() == 9900 && clock.elapsed() < 4000, "a list of 9900 contacts is read without freezing the window");
        for (int i = 0; i < 200; ++i) list += "More " + QByteArray::number(i) + "," + address(40000 + i).toLatin1() + "\r\n";
        check(!book.readImport(list).error.isEmpty(), "a list longer than the book is refused with a reason");
    });
    part("a line of the file that cannot be read", [&] {
        const auto file = home.path() + "/mixed.json";
        {
            QFile mixed(file);
            if (!mixed.open(QIODevice::WriteOnly)) throw std::runtime_error("file");
            mixed.write("{\"schema\":\"PGN_ADDRESS_BOOK_V1\",\"contacts\":[{\"name\":\"From a later version\",\"address\":\"pgnx1future\"}]}");
        }
        AddressBook mixed(file, true);
        check(!mixed.problem().isEmpty(), "a contact left out is said");
        mixed.save({"Robert", robert, {}, 0, {}});
        QFile again(file);
        check(mixed.contacts().size() == 1 && again.open(QIODevice::ReadOnly) && again.readAll().contains("pgnx1future"), "and stays in the file");
    });
    part("an address book that cannot be opened for a moment", [&] {
        const auto file = home.path() + "/held.json", away = home.path() + "/held-away.json";
        { AddressBook first(file, true); first.save({"Robert", robert, {}, 0, {}}); }
        QFile::rename(file, away);
        QDir().mkpath(file); // stands for a file held by another program
        AddressBook held(file, true);
        check(!held.problem().isEmpty() && QFileInfo(file).isDir() && QDir(home.path()).entryList({"held.json.unreadable*"}, QDir::AllEntries).isEmpty(), "it is said, and nothing is moved away");
        check(!held.save({"Alex", alex, {}, 0, {}}).isEmpty(), "nothing is written over it");
        QDir().rmdir(file);
        QFile::rename(away, file);
        held.refresh();
        check(held.problem().isEmpty() && held.nameOf(robert) == "Robert", "and the contacts are there as soon as it opens");
    });
    part("two windows save together", [&] {
        const auto file = home.path() + "/shared.json";
        AddressBook one(file, true), two(file, true);
        QList<pgn::wallet::Contact> lists[2];
        for (int i = 0; i < 60; ++i) lists[i % 2].append({QString("Miner %1").arg(i), address(50000 + i), {}, 0, {}});
        QString faults[2];
        const auto write = [&](AddressBook& book, int side) { for (const auto& contact : lists[side]) if (const auto fault = book.save(contact); !fault.isEmpty()) faults[side] = fault; };
        std::thread other([&] { write(two, 1); });
        write(one, 0);
        other.join();
        AddressBook read(file, true);
        std::cout << "TOGETHER " << read.contacts().size() << " of 60 contacts" << std::endl;
        check(read.contacts().size() == 60 && faults[0].isEmpty() && faults[1].isEmpty(), "no contact of either is lost");
        QLockFile turn(file + ".lock");
        check(turn.tryLock(0) && !one.save({"Late", address(50100), {}, 0, {}}).isEmpty() && !one.findName("Late"), "whoever cannot have its turn is told, and nothing is half done");
    });
    part("files that are no list of contacts", [&] {
        check(book.readImport(QByteArray(AddressBook::LargestFile + 1, 'a')).error.contains("too large"), "a file too large is said too large");
        QByteArray rows;
        for (int i = 0; i < 9000; ++i) rows += QByteArray("one,two,three,four,five,six,seven,eight,nine,ten,eleven,twelve") + (i == 8000 ? "," + address(5).toLatin1() : QByteArray()) + "\n";
        check(book.readImport(rows).error.contains("No address"), "an address is looked for in the first lines only");
    });
    part("a node that is not there", [&] {
        QMainWindow view;
        view.setProperty("pgn_core_link_state", "stopped");
        bool answers = false;
        auto* alone = new WalletAccountPanel(core.request(), [&] { return answers; }, &hub, true, false, nullptr);
        view.setCentralWidget(alone);
        view.resize(1280, 640);
        view.show();
        alone->refreshWallet();
        settle(700); // longer than the time an outline stays at least
        auto* turns = dynamic_cast<LoadingOutline*>(alone->findChild<QWidget*>("pgn-loading-outline"));
        check(turns && turns->current().isEmpty(), "nothing turns for a node that is stopped");
        check(text(view, "pgn-wallet-balance-hint").contains("The node is not running"), "and it is said");
        picture(view, "node-stopped");
        view.setProperty("pgn_core_link_state", "starting");
        alone->refreshWallet();
        settle(300);
        check(turns && turns->current().contains("Waiting for the node") && text(view, "pgn-wallet-balance-hint").startsWith("Waiting"), "a node that starts is waited for");
        answers = true;
        view.setProperty("pgn_core_link_state", "ready");
        alone->refreshWallet();
        settle(700);
        check(turns && turns->current().isEmpty() && text(view, "pgn-wallet-balance-hint").isEmpty(), "and the wallet comes with it");
    });
    part("one journal for each network", [&] { check(&PaymentJournal::shared(false) != &PaymentJournal::shared(true), "the two networks do not share their payments"); });
    std::cout.flush();
    part("a file of two quotes", [&] { check(!book.readImport("\"\"").error.isEmpty(), "it is refused, and nothing stops"); });
    std::cout << (failures ? "FAIL " : "PASS ") << checks << " checks, " << failures << " failures: coins and names kept safe" << std::endl;
    std::_Exit(failures ? 1 : 0);
}
