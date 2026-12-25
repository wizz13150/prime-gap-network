// Every small question of Horizon opens in the dialog style, asked or not by the code that shows it.
#include "ui/dialog_style.h"
#include "ui/render/horizon_native_frame.h"
#include <QApplication>
#include <QDir>
#include <QLineEdit>
#include <iostream>

namespace {
int wrong = 0;
QString pictures;
void must(bool good, const char* what) { if (!good) { ++wrong; std::cerr << "FAIL " << what << '\n'; } }
QString roleOf(const QAbstractButton* button) { return button->property("horizonDialogButton").toString(); }
void keep(QWidget& window, const char* name)
{
    QCoreApplication::processEvents();
    if (!pictures.isEmpty()) window.grab().save(pictures + '/' + name + ".png");
}
}

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    auto* frames = new HorizonNativeFrameTheme(&app);
    frames->opening = &pgn::ui::dressQuestion;
    if (argc > 1) { pictures = QString::fromLocal8Bit(argv[1]); QDir().mkpath(pictures); }
    QWidget main;
    main.setStyleSheet("QWidget{background:#010b10;color:#c9eee7;}");
    main.resize(900, 500);
    main.show();

    QMessageBox restart(QMessageBox::Question, "Restart node",
        "Restart the node of this computer?\nIt stops cleanly, then starts again. Mining pauses until it is back.", QMessageBox::Yes | QMessageBox::No, &main);
    restart.setDefaultButton(QMessageBox::No);
    restart.show();
    keep(restart, "1-restart-node");
    must(roleOf(restart.button(QMessageBox::Yes)) == "primary", "the button that acts stands out");
    must(roleOf(restart.button(QMessageBox::No)) == "discreet", "the other one is quiet");
    must(restart.defaultButton() == restart.button(QMessageBox::No), "Return keeps the answer the caller chose");
    must(static_cast<QPushButton*>(restart.button(QMessageBox::No))->isDefault(), "and the window knows it");
    must(restart.text().contains("font-weight:600") && restart.text().contains("Mining pauses"), "the question, then what it means");
    const auto text = restart.text();
    restart.hide();
    restart.show();
    must(restart.text() == text, "opened again, it is not dressed twice");
    restart.hide();

    QMessageBox danger(QMessageBox::Warning, "Clear history", "Delete the history kept on this computer? It cannot be brought back.", QMessageBox::Cancel, &main);
    auto* erase = danger.addButton("Delete history", QMessageBox::DestructiveRole);
    danger.show();
    keep(danger, "2-danger");
    must(roleOf(erase) == "danger", "what destroys is written in red");
    must(danger.text().contains("this computer?</div>"), "one line is cut after its question");
    danger.hide();

    QMessageBox told(QMessageBox::Information, "Update not installed",
        "The last update could not finish, so Horizon put the previous version back.\nYour wallet, chain data and mining were kept.\n\n"
        "You can try again with the Updates button at the bottom of the window.", QMessageBox::Ok, &main);
    told.show();
    keep(told, "3-told");
    told.hide();

    QMessageBox other(QMessageBox::Warning, "Restart node", {}, QMessageBox::Ok, &main);
    other.setTextFormat(Qt::PlainText);
    other.setText("<b>not bold</b> & said by another program");
    other.show();
    must(other.text().contains("&lt;b&gt;not bold&lt;/b&gt; &amp; said"), "a text from outside stays text");
    keep(other, "4-from-outside");
    other.hide();

    QMessageBox own(QMessageBox::Question, "Chat", "Delete this message?", QMessageBox::Cancel, &main);
    own.setStyleSheet("QLabel{color:red;}");
    own.show();
    must(own.text() == "Delete this message?" && own.styleSheet() == "QLabel{color:red;}", "a window with its own style keeps it");
    own.hide();

    QInputDialog name(&main);
    name.setWindowTitle("Create PGN wallet");
    name.setLabelText("Wallet name (letters, digits, _ or -)");
    name.show();
    keep(name, "5-name");
    must(name.styleSheet() == pgn::ui::dialogStyle(), "a question with a field too");
    auto* line = name.findChild<QLineEdit*>();
    must(line && line->focusPolicy() != Qt::NoFocus, "its field takes the keys");
    name.hide();

    QInputDialog many(&main);
    many.setWindowTitle("Watch addresses (read only)");
    many.setLabelText("Public addresses to watch, one per line (up to 20).\nNo private key is asked.");
    many.setOption(QInputDialog::UsePlainTextEditForTextInput);
    many.show();
    keep(many, "6-many");
    many.hide();

    std::cout << (wrong ? "FAILED" : "PASS dialog style") << '\n';
    return wrong ? 1 : 0;
}
