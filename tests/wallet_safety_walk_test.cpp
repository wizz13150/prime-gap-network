// What must never happen with coins and names: paying twice because an answer was lost, paying a look-alike without being
// told, a list of contacts that brings a trap. Played with real clicks and keys; every check is counted, and a failed one
// does not stop the next, so an older version shows all it lacks.
// Usage: pgn-wallet-safety-walk [folder for the pictures]
#include "ui/network_metrics_view.h"
#include "ui/render/horizon_workspace_style.h"
#include "ui/wallet_account_panel.h"
#include "wallet/payment_journal.h"
#include "wallet_fake.h"
#include "wallet_human.h"
#include <QCheckBox>
#include <QFile>
#include <QMainWindow>
#include <QPlainTextEdit>
#include <QTemporaryDir>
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
    try { play(); } catch (const std::exception& fault) { ++failures; std::cout << "LACKS " << name << ": " << fault.what() << std::endl; }
    for (int i = 0; i < 3 && QApplication::activeModalWidget(); ++i) { QApplication::activeModalWidget()->close(); settle(); }
    std::cout << "PART " << name << " done" << std::endl;
}
QJsonObject exact(const QJsonObject& fields) { return {{"_pgn_atomic", fields}}; }
}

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
        check(core.sent.size() == 1 && core.sent[0][0] == robert && core.sent[0][1] == "12.5000000000", "the address and the amount of the review are the ones sent");
        check(text(window, "pgn-wallet-send-message").contains("may still have left"), "a lost answer is said");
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
        const QString txid(64, 'c');
        core.entries.prepend(FakeCore::entry("send", -125000000000LL, robert, QDateTime::currentSecsSinceEpoch(), 0, txid));
        core.tip += "+";
        panel->refreshWallet();
        settle(150);
        check(journal.unanswered("core:PGN").isEmpty(), "the payment without an answer is matched with the history");
        check(journal.payment(txid).has_value(), "and takes its transaction");
        check(text(window, "pgn-wallet-send-message").contains("did leave"), "the user is told that it left");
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
        core.held({}, "Core RPC error (-6): Insufficient funds");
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
        field(window, "pgn-wallet-recipient")->setText(alex);
        core.held(QString(64, 'd'), {});
        core.waits = false;
        settle();
        check(core.sent.last()[0] == stranger && core.sent.last()[1] == "3.0000000000", "the reviewed address was paid");
        check(!text(window, "pgn-wallet-send-message").contains("Alex"), "the message does not name somebody else");
        check(field(window, "pgn-wallet-recipient")->text() == alex, "what the user has typed since stays");
        picture(window, "field-changed-while-sending");
    });
    part("the Mining wallet stops in the middle of a payment", [&] {
        QString failure = "The wallet operation was interrupted.";
        int paid = 0;
        const auto mining = [&](const QString& method, const QJsonArray& args, FakeCore::Done done) {
            if (method == "getwalletinfo") return done(QJsonObject{{"account_status", "Ready"}, {"payment_pending", false}}, {});
            if (method == "getbalances") return done(QJsonObject{{"mine", exact({{"trusted", "9000000000000"}, {"immature", "0"}})}}, {});
            if (method == "listtransactions") return done(QJsonArray{}, {});
            if (method == "listreceivedbyaddress") return done(QJsonArray{QJsonObject{{"label", "Local wallet"}, {"address", address(61)}}}, {});
            if (method == "quotePayment") return done(QJsonObject{{"recipient", args[0]}, {"amount_atomic", args[1]}, {"fee_atomic", "15300"}}, {});
            if (method == "commitPayment") { ++paid; return done({}, failure); }
            done({}, "Unexpected " + method);
        };
        panel->selectProvider(mining, [] { return true; }, true);
        panel->refreshWallet();
        settle(150);
        fill(address(70), "7");
        review();
        click(*dialog(), "pgn-wallet-review-send");
        settle();
        check(paid == 1 && journal.unanswered("mining").size() == 1, "the payment is kept: it may have been signed");
        check(text(window, "pgn-wallet-send-message").contains("may still have left"), "and the user is told so");
        picture(window, "mining-wallet-interrupted");
        failure = "The network changed. Review the payment again.";
        fill(address(71), "7");
        review();
        click(*dialog(), "pgn-wallet-review-send");
        settle();
        check(journal.unanswered("mining").size() <= 1 && !text(window, "pgn-wallet-send-message").contains("may still"), "a refusal stays a refusal");
        panel->selectProvider(core.request(), [] { return true; }, false);
        panel->refreshWallet();
        settle(150);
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
    part("one journal for each network", [&] { check(&PaymentJournal::shared(false) != &PaymentJournal::shared(true), "the two networks do not share their payments"); });
    std::cout.flush();
    part("a file of two quotes", [&] { check(!book.readImport("\"\"").error.isEmpty(), "it is refused, and nothing stops"); });
    std::cout << (failures ? "FAIL " : "PASS ") << checks << " checks, " << failures << " failures: coins and names kept safe" << std::endl;
    std::_Exit(failures ? 1 : 0);
}
