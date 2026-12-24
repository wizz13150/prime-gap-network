// The large tabs from the keyboard: the right tab opens, and nothing typed is ever lost.
#include "ui/render/horizon_coin_navigation.h"
#include "ui/tab_keys.h"
#include <QButtonGroup>
#include <QDialog>
#include <QElapsedTimer>
#include <QLineEdit>
#include <QMenu>
#include <QPlainTextEdit>
#include <QStackedWidget>
#include <QVBoxLayout>
#include <QWindow>
#include <cstdio>

static int failures = 0, checks = 0;
static void check(bool ok, const char* what) { ++checks; if (!ok) { ++failures; std::printf("FAIL: %s\n", what); } }

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    QWidget window; window.resize(1200, 700);
    auto* box = new QVBoxLayout(&window);
    auto* bar = new QWidget; auto* barBox = new QHBoxLayout(bar);
    auto* group = new QButtonGroup(&window); group->setExclusive(true);
    QVector<QPushButton*> primary;
    for (const auto* name : {"PGN", "WALLET", "SOCIAL"}) { auto* button = new QPushButton(name); button->setCheckable(true); barBox->addWidget(button); group->addButton(button, int(primary.size())); primary.append(button); }
    primary[0]->setChecked(true);
    box->addWidget(bar);
    auto* major = new QStackedWidget; box->addWidget(major, 1);
    auto* mining = new QWidget; auto* miningBox = new QVBoxLayout(mining);
    auto* tabs = new QTabWidget; for (int i = 0; i < 5; ++i) tabs->addTab(new QPlainTextEdit, QString::number(i));
    auto* navigation = HorizonCoinNavigation(tabs, {{"01 MINING", ""}, {"02 NETWORK WORK", ""}, {"03 NUMBER LENS", ""}, {"04 BENCHMARK", ""}, {"05 DIAGNOSTICS", ""}}, mining);
    miningBox->addWidget(navigation); miningBox->addWidget(tabs, 1); major->addWidget(mining);
    auto* wallet = new QTabWidget; auto* line = new QLineEdit; wallet->addTab(line, "Send"); wallet->addTab(new QWidget, "Other"); major->addWidget(wallet);
    auto* social = new QPlainTextEdit; major->addWidget(social);
    QObject::connect(group, &QButtonGroup::idClicked, major, &QStackedWidget::setCurrentIndex);
    int inner = 0;

    pgn::ui::TabKeys keys(&window);
    const auto pages = navigation->findChildren<QPushButton*>();
    for (int i = 0; i < pages.size(); ++i) keys.add(pages[i], [=] { return primary[0]->isChecked() && tabs->currentIndex() == i; }, primary[0]);
    for (const int i : {1, 2}) keys.add(primary[i], [=] { return primary[i]->isChecked(); });
    window.show(); window.activateWindow(); app.processEvents();

    // The way of a real key: Qt asks the field whether it wants it, then its shortcuts, then the window hands it to the field.
    // The fields ask for a few keys themselves: "taken" is said by our keys alone, which stop the event on its way.
    const auto press = [&](int key, Qt::KeyboardModifiers held, const QString& text = {}, quint32 scan = 0) {
        const quint32 code = scan ? '0' + scan - 9 : 0; // Windows and Linux name the row of digits differently
        QObject* field = window.focusWidget() ? window.focusWidget() : &window;
        QKeyEvent asked(QEvent::ShortcutOverride, key, held, scan, code, 0, text); asked.ignore();
        QApplication::sendEvent(field, &asked);
        QKeyEvent down(QEvent::KeyPress, key, held, scan, code, 0, text);
        if (asked.isAccepted() || (key != Qt::Key_1 || !held)) QApplication::sendEvent(window.windowHandle(), &down); else ++inner; // a shortcut of a page would have it
        app.processEvents();
    };
    const auto at = [&] { return major->currentIndex() ? 5 + major->currentIndex() : 1 + tabs->currentIndex(); };
    for (const int tab : {3, 6, 2, 7, 1, 5, 4}) { press(Qt::Key_0 + tab, Qt::ControlModifier); check(at() == tab, "Ctrl and a digit open the tab of that number"); }
    press(Qt::Key_9, Qt::ControlModifier); check(at() == 4, "a number without a tab does nothing");
    check(pages[4]->isChecked() == false && pages[3]->isChecked() && primary[0]->isChecked(), "the drawn bars follow");
    press(Qt::Key_1, Qt::ControlModifier);
    for (const int tab : {2, 3, 4, 5, 6, 7, 1}) { press(Qt::Key_Tab, Qt::ControlModifier); check(at() == tab, "Ctrl+Tab goes on, and round"); }
    for (const int tab : {7, 6, 5}) { press(Qt::Key_Backtab, Qt::ControlModifier | Qt::ShiftModifier); check(at() == tab, "Ctrl+Shift+Tab comes back"); }
    // A French keyboard: the key of 2 writes é.
    press(Qt::Key_Eacute, Qt::ControlModifier, {}, 11); check(at() == 2, "the row of digits works on a French keyboard");

    press(Qt::Key_6, Qt::ControlModifier); line->setFocus();
    press(Qt::Key_4, Qt::NoModifier, "4"); press(Qt::Key_2, Qt::KeypadModifier, "2"); press(Qt::Key_Exclam, Qt::ShiftModifier, "!");
    press(Qt::Key_BraceLeft, Qt::ControlModifier | Qt::AltModifier, "{");
    check(line->text().startsWith("42!") && at() == 6, "digits, Shift and AltGr stay in the field");
    press(Qt::Key_1, Qt::ControlModifier | Qt::AltModifier); check(at() == 6, "Ctrl with another key is not taken");
    press(Qt::Key_3, Qt::ControlModifier); press(Qt::Key_6, Qt::ControlModifier); check(line->text().startsWith("42!"), "what was typed is still there");
    press(Qt::Key_7, Qt::ControlModifier); social->setFocus(); inner = 0; press(Qt::Key_1, Qt::ControlModifier);
    check(at() == 1 && inner == 0, "the large tab answers, not a page of Social under the same key");

    QWidget cover(&window); cover.setGeometry(window.rect()); cover.show(); app.processEvents();
    press(Qt::Key_6, Qt::ControlModifier); press(Qt::Key_Tab, Qt::ControlModifier); check(at() == 1, "nothing moves behind a page laid over the window");
    cover.hide(); app.processEvents();
    QMenu menu(&window); menu.addAction("One"); menu.popup(window.mapToGlobal(QPoint(50, 50))); app.processEvents();
    press(Qt::Key_6, Qt::ControlModifier); check(at() == 1, "nothing moves behind an open menu"); menu.close(); app.processEvents();
    QDialog question(&window); question.setModal(true); question.show(); app.processEvents();
    press(Qt::Key_6, Qt::ControlModifier); check(at() == 1, "nothing moves behind a question"); question.close(); app.processEvents();
    window.activateWindow(); app.processEvents(); press(Qt::Key_6, Qt::ControlModifier); check(at() == 6, "once it is closed the keys answer again");
    check(pages[0]->toolTip().endsWith("Ctrl+1") && pages[4]->toolTip().endsWith("Ctrl+5"), "the tabs say their key under the mouse");

    QElapsedTimer clock; clock.start(); QKeyEvent letter(QEvent::KeyPress, Qt::Key_A, Qt::NoModifier, "a");
    for (int i = 0; i < 1000000; ++i) keys.eventFilter(line, &letter);
    std::printf("one key typed costs %.0f ns more\n%d checks, %d failure(s)\n", clock.nsecsElapsed() / 1e6, checks, failures);
    return failures ? 1 : 0;
}
