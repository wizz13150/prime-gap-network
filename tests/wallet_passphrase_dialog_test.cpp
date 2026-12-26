// The passphrase window of a wallet: what it asks, what it sends to Core, and that the words leave with their answer.
#include "ui/wallet_passphrase_dialog.h"

#include <QApplication>
#include <QDir>
#include <QTemporaryDir>

#include <cstdio>
#include <cstdlib>

using pgn::ui::WalletPassphraseDialog;

static void check(bool ok, const char* what)
{
    if (!ok) { std::printf("FAIL %s\n", what); std::exit(1); }
}

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    QTemporaryDir home;
    QDir out(argc > 1 ? argv[1] : home.path());
    out.mkpath(".");
    QString method;
    QJsonArray words;
    std::function<void(QJsonValue, QString)> answer;
    int done = 0, backups = 0;
    const auto open = [&](bool change) {
        auto* window = new WalletPassphraseDialog([&](const QString& name, const QJsonArray& args, std::function<void(QJsonValue, QString)> reply) { method = name; words = args; answer = std::move(reply); },
                                                  "savings", change, [&] { ++done; }, [&] { ++backups; }, nullptr);
        window->show();
        return QPointer<WalletPassphraseDialog>(window);
    };
    const auto line = [](QWidget* window, const char* name) { return window->findChild<QLineEdit*>(name); };
    const auto type = [](QLineEdit* field, const QString& text) { field->setText(text); emit field->textEdited(text); };
    const auto photo = [&](QWidget* window, const char* name) { app.processEvents(); check(window->grab().save(out.filePath(QString(name) + ".png")), "picture"); };

    auto window = open(false);
    auto* go = window->findChild<QPushButton*>("pgn-wallet-passphrase-go");
    auto* says = window->findChild<QLabel*>("pgn-wallet-passphrase-length");
    auto *next = line(window, "pgn-wallet-passphrase-new"), *again = line(window, "pgn-wallet-passphrase-again");
    check(!line(window, "pgn-wallet-passphrase-now") && next->echoMode() == QLineEdit::Password && !go->isEnabled(), "nothing to say yet");
    photo(window, "01-set");
    type(next, "seven77");
    check(says->text().startsWith("Too short") && !go->isEnabled(), "too short");
    type(next, "eight888");
    type(again, "eight888");
    check(says->text().startsWith("Short") && go->isEnabled(), "short, and said");
    type(next, "green piano walks slowly");
    check(!go->isEnabled(), "not the same");
    photo(window, "02-differs");
    window->findChild<QPushButton*>("pgn-wallet-passphrase-make")->click();
    const auto made = next->text();
    check(made.size() == 23 && made.count('-') == 3 && again->text().isEmpty() && next->echoMode() == QLineEdit::Normal && !go->isEnabled(), "one is made, shown, and still typed again");
    photo(window, "03-made");
    type(again, made);
    check(go->isEnabled() && says->text().startsWith("Good"), "good");
    go->click();
    check(method == "encryptwallet" && words == QJsonArray{made} && !go->isEnabled(), "the request of Core");
    photo(window, "04-working");
    window->reject();
    app.processEvents();
    check(window && window->isVisible(), "the window waits for the answer");
    answer({}, "The node is busy.");
    check(says->text() == "The node is busy." && go->isEnabled() && !done, "a refusal is said, and nothing is lost");
    go->click();
    answer("wallet encrypted", {});
    check(done == 1 && next->text().isEmpty() && again->text().isEmpty() && window->property("pgn_wallet_passphrase_set").toBool(), "the words leave with the answer");
    photo(window, "05-done");
    go->click();
    app.processEvents();
    check(backups == 1 && !(window && window->isVisible()), "then the backup");

    window = open(true);
    go = window->findChild<QPushButton*>("pgn-wallet-passphrase-go");
    auto* now = line(window, "pgn-wallet-passphrase-now");
    says = window->findChild<QLabel*>("pgn-wallet-passphrase-length");
    type(line(window, "pgn-wallet-passphrase-new"), "green piano walks slowly");
    type(line(window, "pgn-wallet-passphrase-again"), "green piano walks slowly");
    check(!go->isEnabled(), "today's one is needed");
    type(now, "wrong");
    photo(window, "06-change");
    go->click();
    check(method == "walletpassphrasechange" && words == QJsonArray{"wrong", "green piano walks slowly"}, "both to Core");
    answer({}, "Error: The wallet passphrase entered was incorrect.");
    check(says->text().startsWith("Today's passphrase") && !window->property("pgn_wallet_passphrase_set").toBool(), "a wrong one is said plainly");
    photo(window, "07-wrong");
    type(now, "right");
    go->click();
    answer({}, {});
    check(done == 2, "changed");
    photo(window, "08-changed");
    window->reject();
    std::puts("PASS wallet-passphrase-dialog");
}
