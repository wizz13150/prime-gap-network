// The address book as people use it: six walks (first time, every day, clumsy hands, the unexpected, a great many, with
// the older functions), played with real clicks and keys in the real page, one picture for each step.
// Usage: pgn-wallet-contacts-walk [folder for the pictures]
#include "ui/network_metrics_view.h"
#include "ui/render/horizon_workspace_style.h"
#include "ui/wallet_account_panel.h"
#include "wallet_fake.h"
#include "wallet_human.h"
#include <QFile>
#include <QFileInfo>
#include <QMainWindow>
#include <QRegularExpression>
#include <QTemporaryDir>
using namespace human;
using namespace pgn::ui;
using pgn::wallet::AddressBook;

int main(int argc, char** argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QTemporaryDir home;
    qputenv("PGN_HORIZON_HOME", home.path().toUtf8());
    QApplication app(argc, argv);
    app.setStyleSheet("QMainWindow,QWidget{background:#010b10;color:#c9eee7;}" + HorizonWorkspaceControlStyle());
    if (argc > 1) { folder = QString::fromLocal8Bit(argv[1]); QDir().mkpath(folder); }
    const auto robert = address(1), alex = address(2), dejan = address(3), stranger = address(4);
    const auto body = robert.mid(6);
    const auto twin = address(77, body.first(3).toLatin1(), body.last(3).toLatin1());
    FakeCore core;
    core.spell = [](const QString& address) { return otherSpelling(address); };
    const auto now = QDateTime::currentSecsSinceEpoch();
    core.entries = {FakeCore::entry("immature", 1714285714286LL, address(50), now - 4000, 7, QString(64, '1')),
                    FakeCore::entry("send", -1010000000000LL, otherSpelling(stranger), now - 90000, 12, QString(64, '2')),
                    FakeCore::entry("receive", 870000000000LL, address(50), now - 200000, 40, QString(64, '3')),
                    FakeCore::entry("send", -25000000000LL, otherSpelling(alex), now - 300000, 60, QString(64, '4'))};
    core.addresses = {QJsonObject{{"address", address(60)}, {"label", "Savings"}, {"amount", 0}, {"txids", QJsonArray{}}}};
    bool complete = true;
    const auto report = [](const char* walk) { std::cout << "WALK " << walk << ": " << std::exchange(clicks, 0) << " clicks, " << std::exchange(keys, 0) << " keys\n"; };
    QMainWindow window;
    try {
        NetworkMetricsHub hub([](int, auto done) { done({}, "no network here"); });
        auto* panel = new WalletAccountPanel(core.request(), [] { return true; }, &hub, true, false, nullptr);
        window.setCentralWidget(panel);
        window.resize(1440, 740);
        window.show();
        window.activateWindow();
        panel->refreshWallet();
        settle();
        auto& book = AddressBook::shared(true);
        const auto dialog = [] { return QApplication::activeModalWidget(); };
        const auto text = [](QWidget& root, const char* name) { return see<QLabel>(root, name)->text(); };
        const auto field = [](QWidget& root, const char* name) { return see<QLineEdit>(root, name); };
        const auto focused = [](const char* name) { return QApplication::focusWidget() && QApplication::focusWidget()->objectName() == name; };
        const auto notice = [&] { return visible(window, "pgn-contacts-notice") ? static_cast<WalletNotice*>(see(window, "pgn-contacts-notice"))->text() : QString(); };
        const auto sendable = [&] { return dialog() && see<QPushButton>(*dialog(), "pgn-wallet-review-send")->isEnabled(); };
        auto* table = panel->findChild<QTableWidget*>("pgn-contacts-table");

        // 1. The first time: an empty book, no explanation from anyone.
        tab(window, "Send");
        picture(window, "send-first-time");
        tab(window, "Contacts");
        picture(window, "contacts-empty");
        for (const auto* name : {"pgn-contacts-welcome", "pgn-contacts-explain"}) {
            const auto* words = see<QLabel>(window, name);
            need(words->height() >= (words->wordWrap() ? words->heightForWidth(words->width()) : words->sizeHint().height()) && words->width() >= (words->wordWrap() ? 480 : words->sizeHint().width()), "the words of an empty book are whole");
        }
        clicks = keys = 0;
        click(window, "pgn-contacts-first");
        need(dialog() && !see<QPushButton>(*dialog(), "pgn-contact-save")->isEnabled(), "an empty contact cannot be saved");
        need(focused("pgn-contact-name"), "the name is ready to be typed");
        type("Robert");
        press(Qt::Key_Tab);
        need(focused("pgn-contact-address"), "Tab goes to the address");
        type(robert.first(9));
        need(text(*dialog(), "pgn-contact-address-state").isEmpty(), "nobody is told off in the middle of an address");
        type(robert.sliced(9));
        need(text(*dialog(), "pgn-contact-address-state").contains("Valid testnet address"), "a right address is said right");
        picture(window, "add-first-contact");
        press(Qt::Key_Return);
        until([&] { return !dialog(); }, 1000, "Enter saves");
        need(book.nameOf(robert) == "Robert" && notice().contains("Robert is in your contacts"), "saved, and said");
        picture(window, "first-contact-saved");
        report("first contact (Contacts already open)");

        click(window, "pgn-contacts-copy-mine");
        need(QApplication::clipboard()->text() == address(60), "my own address, first of all, in one click");

        // 2. Every day, by keyboard then by mouse.
        tab(window, "Send");
        settle();
        clicks = keys = 0;
        click(window, "pgn-wallet-recipient");
        type("rob");
        need(QApplication::activePopupWidget(), "typing rob proposes somebody");
        picture(window, "send-type-rob");
        press(Qt::Key_Down);
        press(Qt::Key_Return);
        need(field(window, "pgn-wallet-recipient")->text() == robert, "the field holds the address, not the name");
        need(text(window, "pgn-wallet-recipient-state").contains("Robert"), "and the name is under it");
        if (focused("pgn-wallet-recipient")) press(Qt::Key_Tab);
        need(focused("pgn-wallet-amount"), "then comes the amount");
        type("2.5");
        picture(window, "send-robert-ready");
        press(Qt::Key_Return);
        until([&] { return dialog() != nullptr; }, 1000, "Enter opens the review");
        need(text(*dialog(), "pgn-wallet-review-name") == "Robert" && QString(text(*dialog(), "pgn-wallet-review-recipient")).remove(QRegularExpression("<[^>]*>")).remove(QChar(0x200b)) == robert,
             "the review shows the name and the whole address");
        need(text(*dialog(), "pgn-wallet-review-warning").startsWith("First payment"), "the first payment is said");
        picture(window, "review-first-payment-robert");
        until(sendable, 5000, "Send opens");
        for (int i = 0; i < 5 && !focused("pgn-wallet-review-send"); ++i) press(Qt::Key_Tab);
        press(Qt::Key_Space);
        until([&] { return core.sent.size() == 1; }, 1000, "paid by keyboard alone");
        settle(100);
        need(text(window, "pgn-wallet-send-message").startsWith("Payment sent to Robert"), "the result names Robert");
        picture(window, "send-paid-robert");
        report("pay Robert by keyboard");
        click(window, "pgn-payee-0");
        need(field(window, "pgn-wallet-recipient")->text() == robert && focused("pgn-wallet-amount"), "one click on Robert fills the form");
        type("1");
        click(window, "pgn-wallet-review-payment");
        until(sendable, 5000, "review");
        need(!text(*dialog(), "pgn-wallet-review-warning").startsWith("First"), "the second payment is not a first one");
        click(*dialog(), "pgn-wallet-review-send");
        until([&] { return core.sent.size() == 2; }, 1000, "paid by mouse");
        settle(100);
        report("pay Robert by mouse");
        click(window, "pgn-pay-again-1");
        need(field(window, "pgn-wallet-amount")->text() == "2.5", "Pay again brings the amount back");
        field(window, "pgn-wallet-recipient")->clear();
        field(window, "pgn-wallet-amount")->clear();

        // A payment from the history gets its name in two gestures.
        tab(window, "History");
        auto* history = see<QTableWidget>(window, "pgn-wallet-transactions");
        need(history->item(0, 2)->text().startsWith("Robert"), "the history names Robert");
        int row = -1;
        for (int i = 0; i < history->rowCount(); ++i) if (history->item(i, 2)->text().contains(otherSpelling(stranger))) row = i;
        need(row >= 0, "the stranger is in the history");
        clicks = keys = 0;
        clickAt(history->viewport(), history->visualItemRect(history->item(row, 1)).center());
        click(window, "pgn-wallet-name-entry");
        need(focused("pgn-contact-name"), "only the name is missing");
        type("Exchange");
        press(Qt::Key_Return);
        settle(60);
        need(history->item(row, 2)->text().startsWith("Exchange") && text(window, "pgn-wallet-entry-name").contains("Exchange"), "named at once");
        picture(window, "history-named");
        report("name somebody from the history");

        // 3. Clumsy hands.
        tab(window, "Contacts");
        picture(window, "contacts-two");
        click(window, "pgn-contacts-add");
        need(dialog(), "the window to add a contact");
        type("robert");
        need(text(*dialog(), "pgn-contact-name-state").contains("already have a contact named Robert"), "the same name is said while typing");
        press(Qt::Key_Tab);
        type("tpgn1qwrongwrongwrongwrong");
        need(!text(*dialog(), "pgn-contact-address-state").isEmpty() && !text(*dialog(), "pgn-contact-address-state").contains("Valid"), "a wrong address is said");
        std::cout << "WRONG ADDRESS says: " << text(*dialog(), "pgn-contact-address-state").toStdString() << "\n";
        picture(window, "add-wrong-address");
        QApplication::clipboard()->setText(" " + twin + "\n");
        press(Qt::Key_A, Qt::ControlModifier);
        press(Qt::Key_Backspace);
        need(visible(*dialog(), "pgn-contact-paste"), "the copied address is offered");
        click(*dialog(), "pgn-contact-paste");
        need(text(*dialog(), "pgn-contact-warning").contains("Robert"), "an address made to look like Robert's is said");
        picture(window, "add-look-alike");
        press(Qt::Key_Escape);
        need(dialog() && text(*dialog(), "pgn-contact-error").contains("isn't saved"), "one Esc too many loses nothing");
        press(Qt::Key_Escape);
        until([&] { return !dialog(); }, 500, "the second one leaves");
        need(book.contacts().size() == 2, "nothing was added");
        for (int i = 0; i < table->rowCount(); ++i) if (table->item(i, 0)->text() == "Robert") { clickAt(table->viewport(), table->visualItemRect(table->item(i, 0)).center()); break; }
        table->setFocus();
        clicks = keys = 0;
        press(Qt::Key_Delete);
        need(book.contacts().size() == 1 && notice().startsWith("Robert was deleted"), "deleted, and said");
        picture(window, "deleted-robert");
        click(*see(window, "pgn-contacts-notice"), "pgn-wallet-notice-act");
        need(book.nameOf(robert) == "Robert" && notice() == "Robert is back.", "Undo brings the contact back");
        table->setFocus();
        press(Qt::Key_Delete);
        press(Qt::Key_Z, Qt::ControlModifier);
        need(book.nameOf(robert) == "Robert", "Ctrl+Z too");
        report("delete by mistake and undo");
        tab(window, "Send");
        click(window, "pgn-wallet-recipient");
        QApplication::clipboard()->setText(twin);
        press(Qt::Key_V, Qt::ControlModifier);
        press(Qt::Key_Tab);
        type("1,5");
        need(field(window, "pgn-wallet-amount")->text() == "1.5", "a comma becomes the point it stands for");
        picture(window, "send-look-alike");
        press(Qt::Key_Return);
        until([&] { return dialog() != nullptr; }, 1000, "review of the look-alike");
        settle(3300);
        need(!sendable(), "the look-alike is not paid without comparing");
        picture(window, "review-look-alike");
        press(Qt::Key_Escape);
        until([&] { return !dialog(); }, 500, "left");
        need(core.sent.size() == 2 && core.paidTo(0) == QList{std::pair(robert, qint64(25000000000))} && core.paidTo(1) == QList{std::pair(robert, qint64(10000000000))}, "only Robert was paid, what the reviews said");

        // 4. The unexpected: a full disk, another window, a damaged file, an answer lost.
        if (const auto small = qEnvironmentVariable("PGN_SMALL_DISK"); !small.isEmpty()) {
            AddressBook full(small + "/book.json", true);
            need(full.save({"First", robert, {}, 0, {}}).isEmpty(), "a small disk takes one contact");
            QFile filler(small + "/filler");
            need(filler.open(QIODevice::WriteOnly), "filler");
            while (filler.write(QByteArray(512, 'x')) == 512 && filler.flush()) {}
            const auto error = full.save({"Second", alex, QString(300, 'n'), 0, {}});
            std::cout << "FULL DISK says: " << error.toStdString() << "\n";
            need(error.contains("disk is full") && full.contacts().size() == 1 && AddressBook(small + "/book.json", true).nameOf(robert) == "First", "a full disk loses nothing");
            // The same by hand: the window stays, with what was typed and the reason.
            ContactDialog typing(full, {}, {"Second", alex, QString(300, 'n'), 0, {}}, &window);
            typing.open();
            until([&] { return dialog(); }, 2000, "the window of a contact");
            press(Qt::Key_Return);
            need(dialog() && see<QLabel>(*dialog(), "pgn-contact-error")->text() == error && see<QLineEdit>(*dialog(), "pgn-contact-address")->text() == alex, "nothing typed is lost");
            picture(window, "full-disk");
            press(Qt::Key_Escape);
            until([&] { return !dialog(); }, 2000, "left");
            filler.close();
            need(QFile::remove(small + "/filler"), "some space again");
            const auto after = full.save({"Second", alex, {}, 0, {}});
            need(after.isEmpty() && full.contacts().size() == 2, "it is saved: " + after.toStdString());
        } else { std::cout << "FULL DISK not tried: this walk is not complete\n"; complete = false; }
        {
            AddressBook other(book.file(), true); // a second Horizon window
            need(other.save({"Dejan", dejan, "tester", 4, {}}).isEmpty(), "saved by the other window");
            need(book.save({"Alex", alex, {}, 1, {}}).isEmpty() && book.nameOf(dejan) == "Dejan" && AddressBook(book.file(), true).contacts().size() == 4, "neither window erases the other");
        }
        {
            const auto file = home.path() + "/locked/book.json";
            AddressBook locked(file, true);
            need(locked.save({"First", robert, {}, 0, {}}).isEmpty(), "saved");
            need(QFile::setPermissions(file, QFileDevice::ReadOwner), "read-only");
            if (QFileInfo(file).isWritable()) { std::cout << "READ-ONLY FILE not tried: this user may write everything\n"; complete = false; }
            else {
                const auto error = locked.save({"Second", alex, {}, 0, {}});
                std::cout << "READ-ONLY FILE says: " << error.toStdString() << "\n";
                need(error.contains("read-only") && locked.contacts().size() == 1 && AddressBook(file, true).nameOf(robert) == "First", "a refused file keeps the former book");
                QFile::setPermissions(file, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
                need(locked.save({"Second", alex, {}, 0, {}}).isEmpty() && locked.contacts().size() == 2, "and takes the contact once it may be written");
            }
            QFile block(home.path() + "/no-folder");
            need(block.open(QIODevice::WriteOnly), "a file where the folder should be");
            AddressBook nowhere(home.path() + "/no-folder/book.json", true);
            const auto error = nowhere.save({"First", robert, {}, 0, {}});
            std::cout << "NO FOLDER says: " << error.toStdString() << "\n";
            need(!error.isEmpty() && nowhere.contacts().isEmpty(), "no folder: said, and no contact that would be gone tomorrow");
        }
        {
            // One address, however it is written.
            const auto file = home.path() + "/spellings.json";
            AddressBook one(file, true);
            auto cut = robert;
            for (int i = int(cut.size()) / 4 * 4; i > 0; i -= 4) cut.insert(i, i % 8 ? " " : "\u200b\n");
            need(one.save({"Robert", " " + cut + "\t", {}, 0, {}}).isEmpty() && one.contacts().first().address == robert, "cut by spaces, it is kept whole");
            for (const auto& written : {robert, robert.toUpper(), otherSpelling(robert), cut}) need(one.save({"Bob", written, {}, 0, {}}).contains("it belongs to Robert"), "the same address is the same contact");
            const auto list = one.readImport(("name,address\r\nBob," + robert.toUpper() + "\r\nAlex," + alex + "\r\nAlexander," + otherSpelling(alex) + "\r\n").toUtf8());
            need(list.fresh.size() == 1 && list.refused.size() == 2, "nor does a list bring it twice");
            // A file written by another hand.
            QFile twice(file);
            need(twice.open(QIODevice::WriteOnly) && twice.write(QJsonDocument(QJsonObject{{"schema", "PGN_ADDRESS_BOOK_V1"}, {"contacts", QJsonArray{
                QJsonObject{{"name", "Robert"}, {"address", robert}, {"note", "leader"}}, QJsonObject{{"name", "Bob"}, {"address", robert.toUpper()}, {"note", "friend"}},
                QJsonObject{{"name", "Alex"}, {"address", alex}}}}}).toJson()) > 0, "written");
            twice.close();
            AddressBook read(file, true);
            need(read.contacts().size() == 2 && read.nameOf(robert) == "Robert" && read.find(robert)->note == "leader \u00b7 also named Bob \u00b7 friend" && read.problem().isEmpty(), "one single contact, and nothing of the other is lost");
        }
        {
            const auto file = home.path() + "/broken.json";
            QFile broken(file);
            need(broken.open(QIODevice::WriteOnly) && broken.write("{\"schema\":\"PGN_ADDR") > 0, "broken file");
            broken.close();
            AddressBook damaged(file, true);
            need(damaged.contacts().isEmpty() && !damaged.problem().isEmpty(), "a damaged book is said");
            std::cout << "DAMAGED BOOK says: " << damaged.problem().toStdString() << "\n";
            need(damaged.save({"New", robert, {}, 0, {}}).isEmpty(), "and does not stop the user");
            need(QDir(home.path()).entryList({"broken.json.*"}).size() >= 1, "and stays on the disk");
        }
        tab(window, "Send");
        field(window, "pgn-wallet-recipient")->clear();
        click(window, "pgn-wallet-recipient");
        type("Dejan");
        press(Qt::Key_Escape); // closes the list; the whole name is enough
        press(Qt::Key_Tab);
        need(field(window, "pgn-wallet-recipient")->text() == dejan, "a whole name typed and left is that contact");
        press(Qt::Key_A, Qt::ControlModifier);
        type("3");
        core.sendError = "Core RPC read failed (4): timed out";
        press(Qt::Key_Return);
        until(sendable, 5000, "review");
        click(*dialog(), "pgn-wallet-review-send");
        until([&] { return visible(window, "pgn-wallet-send-message"); }, 1000, "the lost answer is said");
        settle(60);
        need(pgn::wallet::PaymentJournal::shared(true).unanswered("core:PGN").size() == 1, "the payment without an answer is kept");
        picture(window, "send-answer-lost");
        core.sendError.clear();
        report("the unexpected");

        // 5. A great many, long names, small and large windows.
        QByteArray list("name,address,note\r\n");
        for (int i = 0; i < 1000; ++i)
            list += "\"Miner " + QByteArray::number(i) + (i % 50 ? "" : " with a name as long as the names people give") + "\"," + address(1000 + i).toLatin1() + ",\"row " + QByteArray::number(i) + "\"\r\n";
        list += "Broken,tpgn1qnotanaddressatall00000,x\r\nRobert," + robert.toLatin1() + ",\r\n";
        const auto csv = home.path() + "/list.csv";
        {
            QFile file(csv);
            need(file.open(QIODevice::WriteOnly) && file.write(list) == list.size(), "list");
        }
        auto* page = static_cast<WalletContactsPage*>(panel->findChild<QWidget*>("pgn-wallet-contacts-page"));
        page->chooseFile = [&](bool save) { return save ? home.path() + "/out" : csv; };
        tab(window, "Contacts");
        QElapsedTimer clock;
        clock.start();
        click(window, "pgn-contacts-import");
        const auto reading = clock.elapsed();
        need(dialog(), "the import is shown before it is done");
        picture(window, "import-review");
        need(!text(*dialog(), "pgn-contacts-import-refused").isEmpty(), "the line left out is named");
        clock.restart();
        click(*dialog(), "pgn-contacts-import-go");
        const auto adding = clock.elapsed();
        need(book.contacts().size() == 1004, "a thousand contacts");
        settle(100);
        picture(window, "contacts-thousand");
        click(window, "pgn-contacts-search");
        clock.restart();
        type("miner 77");
        const auto typing = clock.elapsed();
        need(text(window, "pgn-contacts-count") == "11 of 1004", "search");
        picture(window, "contacts-search");
        press(Qt::Key_Down);
        need(QApplication::focusWidget() == table, "Down goes to the list");
        press(Qt::Key_Return);
        need(field(window, "pgn-wallet-recipient")->text() == book.findName("Miner 77")->address, "Enter pays the chosen one");
        clock.restart();
        tab(window, "Contacts");
        const auto opening = clock.elapsed();
        std::cout << "THOUSAND read " << reading << " ms, added " << adding << " ms, 8 letters typed " << typing << " ms, page opened " << opening
                  << " ms (a click waits 40 ms here, a key 15 ms)\n";
        click(window, "pgn-contacts-search");
        press(Qt::Key_Escape);
        for (const auto size : {QSize(960, 555), QSize(1280, 640), QSize(1920, 920)}) {
            window.resize(size);
            settle(80);
            if (window.width() > size.width() || window.height() > size.height()) {
                std::cout << "CUT needs " << window.width() << "x" << window.height() << " in " << size.width() << "x" << size.height() << "\n";
                for (auto* part : window.findChildren<QWidget*>())
                    if (part->minimumSizeHint().width() > 560 || part->minimumWidth() > 560)
                        std::cout << "  " << part->metaObject()->className() << " " << part->objectName().toStdString() << " needs " << part->minimumSizeHint().width() << " in " << part->parentWidget()->objectName().toStdString() << [&] { QString in; for (auto* child : part->findChildren<QWidget*>(Qt::FindDirectChildrenOnly)) in += QString(" | %1 %2").arg(child->objectName().isEmpty() ? child->metaObject()->className() : child->objectName()).arg(std::max(child->minimumWidth(), child->minimumSizeHint().width())); return in.toStdString(); }() << "\n";
            }
            tab(window, "Contacts");
            picture(window, QString("contacts-%1").arg(size.width()));
            tab(window, "Send");
            settle(60);
            picture(window, QString("send-%1").arg(size.width()));
        }
        window.resize(1440, 740);
        tab(window, "Contacts");
        click(window, "pgn-contacts-export");
        need(QFileInfo::exists(home.path() + "/out.csv") && notice().contains("1004 contacts saved"), "exported");
        {
            AddressBook again(home.path() + "/again.json", true);
            QFile file(home.path() + "/out.csv");
            need(file.open(QIODevice::ReadOnly), "read back");
            const auto back = again.readImport(file.readAll());
            need(back.fresh.size() == 1004 && back.refused.isEmpty(), "what goes out comes back whole");
        }
        report("a thousand contacts");

        // 6. With what was there before.
        click(window, "pgn-contacts-search");
        type("robert");
        press(Qt::Key_Down);
        press(Qt::Key_F2);
        need(dialog(), "F2 edits");
        type("Robert the leader");
        press(Qt::Key_Return);
        until([&] { return !dialog(); }, 500, "renamed");
        click(window, "pgn-contact-history");
        settle(60);
        int his = 0, others = 0;
        for (int i = 0; i < history->rowCount(); ++i)
            if (!history->isRowHidden(i)) ++(history->item(i, 2)->text().startsWith("Robert the leader") ? his : others);
        need(visible(window, "pgn-wallet-history-search") && his == 2 && others == 0, "one click from a contact to the payments with them");
        picture(window, "payments-with-robert");
        field(window, "pgn-wallet-history-search")->clear();
        tab(window, "History");
        bool renamed = false;
        for (int i = 0; i < history->rowCount(); ++i) renamed = renamed || history->item(i, 2)->text().startsWith("Robert the leader");
        need(renamed, "the new name is in the history");
        tab(window, "Send");
        settle(60);
        renamed = false;
        for (auto* tile : window.findChildren<QPushButton*>()) renamed = renamed || (tile->isVisible() && tile->accessibleName() == "Send to Robert the leader");
        need(renamed, "and in Send");
        picture(window, "renamed-in-send");
        // The wallet is changed while the review is open: nothing leaves.
        field(window, "pgn-wallet-recipient")->setText(robert);
        click(window, "pgn-wallet-amount");
        press(Qt::Key_A, Qt::ControlModifier);
        type("4");
        press(Qt::Key_Return);
        until([&] { return dialog() != nullptr; }, 1000, "review");
        const auto before = core.sent.size();
        FakeCore second;
        second.name = "Savings";
        panel->selectProvider(second.request(), [] { return true; }, false);
        until([&] { return !dialog(); }, 1000, "the review closes with its wallet");
        settle(60);
        need(core.sent.size() == before && second.sent.isEmpty() && field(window, "pgn-wallet-recipient")->text().isEmpty(), "nothing leaves, from neither wallet");
        need(book.contacts().size() == 1004, "the contacts serve both wallets");
        picture(window, "other-wallet-same-contacts");
        report("with the older functions");
    } catch (const std::exception& fault) {
        std::cerr << "FAIL " << fault.what() << " (after " << checks << " checks)\n";
        try { picture(window, "FAILED"); } catch (...) {}
        std::cerr.flush();
        std::_Exit(1);
    }
    if (!complete) { std::cout << "SKIPPED " << checks << " checks passed, and the full disk was not tried: set PGN_SMALL_DISK to a folder on a very small disk" << std::endl; std::_Exit(77); }
    std::cout << "PASS " << checks << " checks: the address book walked by hand" << std::endl;
}
