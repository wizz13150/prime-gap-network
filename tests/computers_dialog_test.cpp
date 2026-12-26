#include "ui/computers_dialog.h"

#include <QApplication>
#include <QDir>
#include <QTimer>
#include <cstdio>
#include <cstdlib>

using namespace pgn::ui;
namespace {
void check(bool ok, const char* what)
{
    if (ok) return;
    std::fprintf(stderr, "FAIL: %s\n", what);
    std::exit(1);
}
template <class T> T* control(QWidget& in, const char* name)
{
    auto* found = dynamic_cast<T*>(in.findChild<QWidget*>(name)); // the painted classes have no Q_OBJECT of their own
    check(found, name);
    return found;
}
} // namespace

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    QApplication::setStyle("Fusion");
    check(argc == 2, "usage: pgn-computers-dialog-test <image-directory>");
    const QDir out(argv[1]);
    QDir().mkpath(out.absolutePath());
    int adds = 0, cancels = 0, stops = 0, again = 0, finished = 0;
    QStringList joined, removed;
    QVector<bool> compared;
    QVector<ComputerCard> given;
    QString givenTo;
    ComputersActions actions;
    actions.add = [&] { ++adds; };
    actions.cancel = [&] { ++cancels; };
    actions.stopAll = [&] { ++stops; };
    actions.allowAgain = [&] { ++again; };
    actions.finish = [&] { ++finished; };
    actions.join = [&](const QString& code) { joined << code; };
    actions.remove = [&](const QString& id) { removed << id; };
    actions.compared = [&](bool same) { compared << same; };
    actions.allow = [&](const QString& id, const QVector<ComputerCard>& cards) { givenTo = id; given = cards; };
    QWidget window;
    auto* view = new ComputersDialog(actions, &window);
    QPointer<ComputersDialog> alive(view);
    view->show();
    const auto photo = [&](const char* name) {
        app.processEvents();
        view->adjustSize();
        app.processEvents();
        check(view->grab().save(out.filePath(QString(name) + ".png")), "picture");
    };
    auto* go = control<QPushButton>(*view, "pgn-computers-go");
    auto* danger = control<QPushButton>(*view, "pgn-computers-stop");
    auto* cancel = control<QPushButton>(*view, "pgn-computers-cancel");

    const Computer wizz{"w", "WIZZ", "RTX 3090 · RTX 3060", true, true, {}, {}, {}};
    const QVector<ComputerCard> cards{{"gpu-a", "RTX 3090"}, {"gpu-b", "RTX 3060"}};
    ComputersState state;
    state.computers = {wizz};
    view->present(state);
    check(!danger->isVisible() && go->text() == "Add another computer", "alone: nothing to stop");
    photo("01-alone");
    go->click();
    check(adds == 1, "adding is asked to the service");

    state.step = ComputersState::Step::Code;
    state.code = "K7QM-4R2X";
    view->present(state);
    check(!go->isEnabled(), "no code typed, nothing to continue");
    for (int i = 0; i < 14; ++i) view->picture()->flow().step(140);
    photo("02-code");
    auto* typed = control<QLineEdit>(*view, "pgn-computers-typed");
    typed->setText("abcd efgh");
    emit typed->textEdited(typed->text());
    check(typed->text() == "ABCD-EFGH" && go->isEnabled(), "a code is accepted however it is typed");
    go->click();
    check(joined == QStringList{"ABCD-EFGH"}, "the typed code is used");

    state.step = ComputersState::Step::Compare;
    state.number = "482 019 377";
    state.other = "ALEX";
    state.otherId = "a";
    view->present(state);
    photo("03-compare");
    check(danger->isVisible() && danger->text() == "They differ", "a different number has its own key");
    danger->click();
    go->click();
    check(compared == QVector<bool>{false, true} && stops == 0, "both answers are told, and nothing else");

    state.step = ComputersState::Step::Allow;
    state.cards = cards;
    view->present(state);
    auto* see = control<PillSwitch>(*view, "pgn-computers-see-gpu-a");
    auto* command = control<PillSwitch>(*view, "pgn-computers-command-gpu-a");
    check(!see->isChecked() && !command->isChecked() && go->text() == "Link, allow nothing", "nothing is ticked for the person");
    photo("04-allow-nothing");
    command->click();
    check(see->isChecked() && go->text() == "Allow and link", "commanding implies seeing");
    see->click();
    check(!command->isChecked(), "nobody commands what they cannot see");
    see->click();
    photo("05-allow");
    go->click();
    check(givenTo == "a" && given.size() == 2 && given[0].see && !given[0].command && !given[1].see, "exactly the chosen rights");

    state.step = ComputersState::Step::Waiting;
    view->present(state);
    for (int i = 0; i < 9; ++i) view->picture()->flow().step(140);
    photo("05b-waiting");
    check(!go->isVisible() && cancel->isVisible(), "the other computer has the word");

    state.step = ComputersState::Step::Linked;
    view->present(state);
    if (view->picture()->movement().moving()) view->picture()->movement().hold(620);
    photo("06-linked");
    view->picture()->movement().finish();
    photo("07-linked");
    check(!cancel->isVisible() && go->text() == "Done", "linked");

    state = {};
    auto shown = cards;
    shown[0].see = shown[0].command = shown[1].see = true;
    state.computers = {wizz, {"a", "ALEX", {}, false, true, {}, shown, "started RTX 3090, Dec 12, 19:42"}, {"o", "Old laptop", "RTX 2070", false, false, "Dec 12, 19:42", cards, {}}};
    view->present(state);
    photo("08-list");
    check(danger->isVisible() && danger->text() == "Stop all remote access", "one key stops everything");
    danger->click();
    check(stops == 1, "stop asks no network");
    state.accessOff = true;
    view->present(state);
    photo("09-off");
    check(!danger->isVisible(), "already stopped");
    view->findChild<QPushButton*>("pgn-computers-allow-again")->click();
    check(again == 1, "allowed again only by a click here");
    state.accessOff = false;
    view->present(state);
    control<QPushButton>(*view, "pgn-computer-change")->click();
    check(control<PillSwitch>(*view, "pgn-computers-see-gpu-a") && go->text() == "Save", "rights can change");
    photo("10-change");
    control<PillSwitch>(*view, "pgn-computers-command-gpu-b")->click();
    auto news = state;
    news.computers[2].online = true;
    view->present(news);
    check(control<PillSwitch>(*view, "pgn-computers-command-gpu-b")->isChecked(), "news of the network do not undo a choice");
    go->click();
    check(given.size() == 2 && given[1].command && go->text() == "Add another computer", "saved, and back to the list");
    control<QPushButton>(*view, "pgn-computer-change")->click();
    cancel->click();
    check(alive && go->text() == "Add another computer", "cancel goes back to the list and changes nothing");

    state.step = ComputersState::Step::Failed;
    state.problem = "Nobody answered this code. Check that the other computer is online, then try again.";
    view->present(state);
    photo("11-failed");
    const int before = cancels;
    cancel->click();
    app.sendPostedEvents(nullptr, QEvent::DeferredDelete);
    check(cancels == before + 1 && !alive, "leaving gives the attempt up");
    std::puts("PASS computers-dialog");
}
