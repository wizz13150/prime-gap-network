// The first-start assistant's window (ui/first_run_overlay.h), driven off screen.
// It only collects answers: these tests check what the user sees and what comes out,
// including the two rules of 9 Dec: closing counts as finished (once), and publishing a
// name needs an explicit agreement.
#include "ui/first_run_overlay.h"

#include <QApplication>
#include <QEventLoop>
#include <QTimer>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>

using pgn::app::FirstRunAnswers;
using pgn::app::HorizonRole;
using pgn::ui::FirstRunCard;
using pgn::ui::FirstRunContext;
using pgn::ui::FirstRunHardware;
using pgn::ui::FirstRunResult;
using pgn::ui::FirstRunWindow;

namespace {

// Every failed check is listed, so one run shows them all; a missing control stops the run.
int checks = 0;
int failures = 0;
void need(bool condition, const std::string& why)
{
    ++checks;
    if (condition) return;
    ++failures;
    std::cerr << "first run overlay: FAILED: " << why << std::endl;
}
void must(bool condition, const std::string& why)
{
    ++checks;
    if (!condition) throw std::runtime_error(why);
}

void settle()
{
    QCoreApplication::sendPostedEvents();
    QCoreApplication::processEvents();
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

void press(QWidget* target, int key, Qt::KeyboardModifiers modifiers = Qt::NoModifier)
{
    QKeyEvent down(QEvent::KeyPress, key, modifiers);
    QApplication::sendEvent(target, &down);
    QKeyEvent up(QEvent::KeyRelease, key, modifiers);
    QApplication::sendEvent(target, &up);
}

void click(QWidget* target, QPoint at)
{
    QMouseEvent down(QEvent::MouseButtonPress, QPointF(at), QPointF(target->mapToGlobal(at)), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(target, &down);
    QMouseEvent up(QEvent::MouseButtonRelease, QPointF(at), QPointF(target->mapToGlobal(at)), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(target, &up);
}

// One assistant with everything the tests look at.
struct Assistant {
    std::unique_ptr<FirstRunWindow> window;
    FirstRunCard* card{};
    QAbstractButton* full{};
    QAbstractButton* light{};
    QCheckBox* corpus{};
    QPushButton* next{};
    QPushButton* back{};
    pgn::ui::FirstRunDots* dots{};
    QLineEdit* name{};
    QCheckBox* publish{};
    QCheckBox* autoMine{};
    int answered{};
    std::optional<FirstRunResult> result;
    FirstRunAnswers answers;
    std::function<void(FirstRunHardware)> hardwareFound;
    QString nextFolder, folderError;  // what the folder dialog returns, and what validation says
    QStringList asked;

    explicit Assistant(pgn::app::FirstRunFindings findings = {}, QSize size = {1380, 970}, bool probe = false,
                       std::optional<FirstRunAnswers> current = {})
    {
        FirstRunContext context;
        if (findings.home.isEmpty()) findings.home = "C:/Users/you/AppData/Local/PGN";
        context.findings = findings;
        context.current = current;
        context.defaultCorpusFolder = "C:/Users/you/AppData/Local/PGN/extra-corpus";
        context.animations = false;
        context.pickFolder = [this](QWidget*, const QString& title, const QString&) { asked.append(title); return nextFolder; };
        context.validateCoreFolder = [this](const QString&) { return folderError; };
        context.validateCorpusFolder = [this](const QString&) { return folderError; };
        if (probe) context.probeHardware = [this](QObject*, std::function<void(FirstRunHardware)> done) { hardwareFound = std::move(done); };
        window = std::make_unique<FirstRunWindow>(std::move(context));
        window->resize(size);
        window->show();
        settle();
        card = window->card();
        full = card->findChild<QAbstractButton*>("pgn-first-run-role-full");
        light = card->findChild<QAbstractButton*>("pgn-first-run-role-light");
        corpus = card->findChild<QCheckBox*>("pgn-first-run-corpus");
        next = card->findChild<QPushButton*>("pgn-first-run-next");
        back = card->findChild<QPushButton*>("pgn-first-run-back");
        dots = static_cast<pgn::ui::FirstRunDots*>(card->findChild<QWidget*>("pgn-first-run-dots"));
        name = card->findChild<QLineEdit*>("pgn-first-run-name");
        publish = card->findChild<QCheckBox*>("pgn-first-run-publish");
        autoMine = card->findChild<QCheckBox*>("pgn-first-run-automine");
        must(card && full && light && corpus && next && back && dots && name && publish && autoMine, "every named control exists");
        card->onDone = [this](FirstRunResult how, FirstRunAnswers what) {
            ++answered;
            result = how;
            answers = std::move(what);
        };
    }
    QString text(const char* objectName) const
    {
        auto* label = card->findChild<QLabel*>(objectName);
        must(label != nullptr, std::string("label ") + objectName);
        return label->text();
    }
    template <typename Widget> Widget* find(const char* objectName) const
    {
        auto* widget = static_cast<Widget*>(card->findChild<QWidget*>(objectName)); // not every class has Q_OBJECT
        must(widget != nullptr, std::string("widget ") + objectName);
        return widget;
    }
    bool shown(const QWidget* widget) const { return widget->isVisibleTo(card); }
    void type(const QString& value)
    {
        name->clear();
        for (const auto ch : value) name->insert(QString(ch));
    }
    void toPage(int page)
    {
        while (card->page() < page) next->click();
        while (card->page() > page) back->click();
        settle();
    }
};

void opening()
{
    Assistant a;
    need(a.card->page() == 0 && !a.card->finished() && !a.card->leaving(), "it opens on the first page");
    need(a.full->isChecked() && !a.light->isChecked(), "Full Node is the choice offered");
    need(a.light->isEnabled() && a.light->isCheckable(), "the Light Miner card stays active");
    need(a.full->width() > a.light->width(), "the Full Node card is the larger one");
    need(a.full->accessibleName().contains("recommended"), "and it is the recommended one");
    need(!a.corpus->isChecked() && a.corpus->isEnabled(), "the extra corpus is a wish, off by default");
    need(a.corpus->text().contains("Extra corpus") && a.corpus->accessibleName().contains("coming soon"), "the corpus is announced as coming soon");
    need(a.next->text() == "Continue as Full Node", "the main button names the choice");
    need(!a.shown(a.back), "no Back on the first page");
    need(pgn::ui::first_run::pageCount == 4 && a.dots->current() == 0 && a.dots->accessibleName() == "Page 1 of 4", "four dots, first one current");
    need(a.text("pgn-first-run-step") == "WELCOME TO PGN HORIZON", "the heading welcomes");
    const auto defaults = a.card->answers();
    need(defaults.role == HorizonRole::FullNode && !defaults.extraCorpusWanted && defaults.name.isEmpty() && !defaults.publishName &&
         defaults.autoMine && defaults.existingCoreFolder.isEmpty() && defaults.extraCorpusFolder.isEmpty(), "the default answers");
    need(a.answered == 0, "nothing is answered by opening");
}

void roles()
{
    Assistant a;
    a.corpus->setChecked(true);
    need(a.card->answers().extraCorpusWanted, "the corpus wish is recorded for a Full Node");
    a.light->click();
    need(a.light->isChecked() && !a.full->isChecked(), "the cards exclude each other");
    need(a.next->text() == "Continue as Light Miner", "the button follows the choice");
    need(!a.corpus->isEnabled(), "the corpus option belongs to the Full Node only");
    need(a.card->answers().role == HorizonRole::LightMiner && !a.card->answers().extraCorpusWanted, "a Light Miner carries no corpus wish");
    // Keyboard: the arrows move between the two cards.
    press(a.card, Qt::Key_Left);
    need(a.full->isChecked() && a.next->text() == "Continue as Full Node", "Left selects Full Node");
    need(a.card->answers().extraCorpusWanted, "and its corpus wish is back, untouched");
    press(a.card, Qt::Key_Right);
    need(a.light->isChecked(), "Right selects Light Miner");
    press(a.light, Qt::Key_Space);
    need(a.light->isChecked(), "a chosen card cannot be unchecked into no choice at all");
}

void navigation()
{
    Assistant a;
    a.corpus->setChecked(true);
    a.next->click();
    need(a.card->page() == 1 && a.shown(a.back) && a.next->text() == "Continue", "page 2");
    need(a.text("pgn-first-run-step") == "STEP 2 OF 4 · YOUR DATA" && a.dots->current() == 1 && a.dots->reached() == 1, "heading and dots follow");
    need(a.shown(a.find<QFrame>("pgn-first-run-corpus-row")), "the corpus folder shows because the wish is on");
    a.next->click();
    need(a.card->page() == 2, "page 3");
    a.type("Wizz_31");
    a.publish->setChecked(true);
    a.back->click();
    a.back->click();
    need(a.card->page() == 0 && a.full->isChecked() && a.corpus->isChecked(), "Back keeps the answers of page 1");
    need(a.dots->current() == 0 && a.dots->reached() == 2, "the dots remember how far the user went");
    // A dot brings back a page already seen, never one ahead.
    click(a.dots, a.dots->dot(3).center().toPoint());
    need(a.card->page() == 0, "no jump ahead of the answers");
    click(a.dots, a.dots->dot(2).center().toPoint());
    need(a.card->page() == 2 && a.name->text() == "Wizz_31" && a.publish->isChecked(), "a dot returns to a page seen, answers kept");
    // Keyboard.
    a.name->setFocus();
    a.name->end(false);
    press(a.name, Qt::Key_Backspace);
    need(a.card->page() == 2 && a.name->text() == "Wizz_3", "Backspace in the field edits the name");
    a.name->insert("1");
    need(a.publish->isChecked(), "editing the name keeps the agreement while the name stays valid");
    press(a.card, Qt::Key_Left, Qt::AltModifier);
    need(a.card->page() == 1, "Alt+Left goes back");
    press(a.card, Qt::Key_Backspace);
    need(a.card->page() == 0, "Backspace outside a field goes back");
    press(a.card, Qt::Key_Backspace);
    need(a.card->page() == 0, "and stops on the first page");
    press(a.card, Qt::Key_Return);
    need(a.card->page() == 1, "Enter continues");
    a.toPage(3);
    need(a.next->text() == "Start Horizon" && a.text("pgn-first-run-step") == "STEP 4 OF 4 · READY" && a.dots->accessibleName() == "Page 4 of 4",
         "the last page starts Horizon");
    need(a.answered == 0, "moving between pages answers nothing");
}

void names()
{
    Assistant a;
    a.toPage(2);
    need(a.name->maxLength() == 48 && a.name->validator(), "the field has the rules of the profile");
    need(!a.publish->isEnabled() && !a.publish->isChecked(), "nothing to publish without a name");
    need(a.text("pgn-first-run-publish-text").contains("Publishing is your choice"), "the choice is written before any name");
    a.type("Wizz*31?");
    need(a.name->text() == "Wizz31", "forbidden characters are refused as they are typed");
    a.type(QString(60, 'a'));
    need(a.name->text().size() == 48, "48 characters at most");
    a.type("Wizz_31");
    need(a.text("pgn-first-run-name-state").contains("Looks good"), "a valid name says so");
    // Alex, 10 Dec: "s'il saisit son pseudo, le pseudo est publié". The box ticks itself once a name is typed,
    // and its sentence says what will happen.
    need(a.publish->isEnabled() && a.publish->isChecked(), "a typed name is published by default");
    need(a.card->answers().name == "Wizz_31" && a.card->answers().publishName, "the name goes out with no extra step");
    need(a.text("pgn-first-run-publish-text").contains("Wizz_31") && a.text("pgn-first-run-publish-text").contains("change it later in PROFILE") &&
         a.text("pgn-first-run-publish-text").contains("no other miner"), "the sentence names the name, says it can change and is checked first");
    need(a.publish->accessibleDescription() == a.text("pgn-first-run-publish-text"), "screen readers hear the same sentence");
    // Unticking is respected: the name then stays on this computer.
    a.publish->click();
    need(!a.card->answers().publishName, "unticking keeps the name local");
    need(a.text("pgn-first-run-publish-text").contains("change it later in PROFILE") && a.text("pgn-first-run-publish-text").contains("this computer only"),
         "the unticked box says what happens: local, and a published name can change");
    // An invalid name is said in words, is not kept, and withdraws the agreement.
    a.type(" - ");
    need(a.text("pgn-first-run-name-state").startsWith("Not valid") && a.text("pgn-first-run-name-state").contains("will not be saved"),
         "an invalid name is explained in words");
    need(!a.publish->isEnabled() && !a.publish->isChecked(), "no agreement survives an invalid name");
    need(a.card->answers().name.isEmpty() && !a.card->answers().publishName, "an invalid name is not kept");
    need(a.next->isEnabled(), "and it never blocks the way");
    a.type("Wizz_31");
    need(!a.publish->isChecked(), "a box the user unticked is never ticked again for them");
    a.publish->click();
    a.type(" - ");
    a.type("Wizz_31");
    need(a.publish->isChecked() && a.card->answers().publishName, "a box the user ticked comes back ticked after a typo");
    a.type("PGN");
    need(!a.publish->isEnabled() && a.card->answers().name.isEmpty(), "PGN is the anonymous name: nothing to publish");
    a.type("");
    need(a.card->answers().name.isEmpty() && !a.publish->isEnabled(), "an empty field stays anonymous");
    // The recap of the last page repeats the choice.
    a.type("Ada");
    a.toPage(3);
    need(a.text("pgn-first-run-recap-name") == "Ada\nPublished when ready", "recap: published");
    a.toPage(2);
    a.publish->click();
    a.toPage(3);
    need(a.text("pgn-first-run-recap-name") == "Ada\nKept on this computer", "recap: kept local");
    a.toPage(2);
    a.type("");
    a.toPage(3);
    need(a.text("pgn-first-run-recap-name") == "Anonymous (PGN)", "recap: anonymous");
}

void data()
{
    {
        Assistant nothing;
        nothing.toPage(1);
        need(nothing.text("pgn-first-run-home").startsWith("C:\\Users\\you\\AppData\\Local\\PGN") ||
             nothing.text("pgn-first-run-home").startsWith("C:/Users/you/AppData/Local/PGN"), "the Horizon folder is shown");
        auto* pick = nothing.find<QPushButton>("pgn-first-run-wallet-pick");
        need(nothing.shown(pick) && pick->text() == QString::fromUtf8("I have one…"), "nothing found: the user may point at a folder");
        need(!nothing.shown(nothing.find<QFrame>("pgn-first-run-corpus-row")), "no corpus row without the wish");
        const auto labels = nothing.card->findChildren<QLabel*>();
        const auto says = [&](const QString& sentence) {
            for (const auto* label : labels) if (label->text() == sentence && label->isVisibleTo(nothing.card)) return true;
            return false;
        };
        need(says("Anything to bring along?") && says("Wallet · a new one will be created") && says("Blockchain · will sync from the network"),
             "nothing found: a new wallet and a first sync");
        nothing.toPage(3);
        need(nothing.text("pgn-first-run-recap-wallet") == "New, automatic" && nothing.text("pgn-first-run-recap-chain") == "Sync from network" &&
             nothing.text("pgn-first-run-recap-mode") == "Full Node", "the recap says the same");

        // "I have one…": a refused folder is explained and not kept.
        nothing.toPage(1);
        nothing.nextFolder = "D:/NotCore";
        nothing.folderError = "No wallet was found in this folder.";
        pick->click();
        auto* error = nothing.find<QLabel>("pgn-first-run-core-error");
        need(nothing.asked.size() == 1 && nothing.shown(error) && error->text() == nothing.folderError, "a refused folder says why");
        need(nothing.card->answers().existingCoreFolder.isEmpty() && says("Wallet · a new one will be created"), "and changes nothing");
        // An accepted folder is used for wallet and chain; Undo forgets it.
        nothing.nextFolder = "D:/PGNCore";
        nothing.folderError.clear();
        pick->click();
        need(!nothing.shown(error) && nothing.card->answers().existingCoreFolder == "D:/PGNCore", "an accepted folder is kept");
        need(says("Wallet · from your PGN Core folder") && says("Blockchain · from the same folder") && pick->text() == "Undo", "and shown");
        nothing.light->setChecked(true);
        need(nothing.card->answers().existingCoreFolder.isEmpty(), "a Light Miner brings no node folder");
        nothing.full->setChecked(true);
        nothing.toPage(3);
        need(nothing.text("pgn-first-run-recap-wallet") == "From your folder" && nothing.text("pgn-first-run-recap-chain") == "Existing, sync resumes",
             "the recap follows");
        nothing.toPage(1);
        pick->click();
        need(nothing.card->answers().existingCoreFolder.isEmpty() && pick->text() == QString::fromUtf8("I have one…") && nothing.asked.size() == 2,
             "Undo forgets the folder without asking again");
        // Cancelling the folder dialog changes nothing.
        nothing.nextFolder.clear();
        pick->click();
        need(nothing.asked.size() == 3 && nothing.card->answers().existingCoreFolder.isEmpty() && !nothing.shown(error), "a cancelled dialog");

        // The corpus folder, when the wish is on.
        nothing.corpus->setChecked(true);
        need(nothing.shown(nothing.find<QFrame>("pgn-first-run-corpus-row")), "the corpus row appears with the wish");
        need(nothing.card->answers().extraCorpusWanted && nothing.card->answers().extraCorpusFolder.isEmpty(), "default corpus folder: nothing to store");
        nothing.nextFolder = "E:/corpus";
        nothing.find<QPushButton>("pgn-first-run-corpus-pick")->click();
        need(nothing.card->answers().extraCorpusFolder == "E:/corpus", "a chosen corpus folder is kept");
        nothing.toPage(3);
        need(nothing.text("pgn-first-run-recap-mode") == "Full Node\n+ extra corpus wish", "the recap mentions the wish");
    }
    {
        pgn::app::FirstRunFindings found;
        found.walletFolder = "C:\\Users\\you\\AppData\\Roaming\\PGNCore\\testnet\\wallets";
        found.chainFolder = "C:\\Users\\you\\AppData\\Roaming\\PGNCore\\testnet";
        found.freeBytes = qint64(212) << 30;
        Assistant existing(found);
        existing.toPage(1);
        const auto labels = existing.card->findChildren<QLabel*>();
        const auto says = [&](const QString& sentence) {
            for (const auto* label : labels) if (label->text() == sentence && label->isVisibleTo(existing.card)) return true;
            return false;
        };
        need(says("Wallet · found, it will be reused") && says(found.walletFolder) && says("Blockchain · found, sync resumes"),
             "found data is shown, with its folder");
        need(!existing.shown(existing.find<QPushButton>("pgn-first-run-wallet-pick")), "nothing to ask when a wallet was found");
        need(existing.text("pgn-first-run-home").endsWith("212 GB free"), "free space is shown");
        existing.toPage(3);
        need(existing.text("pgn-first-run-recap-wallet") == "Existing, reused" && existing.text("pgn-first-run-recap-chain") == "Existing, sync resumes",
             "the recap follows");
        // The same page for a Light Miner asks nothing.
        existing.toPage(0);
        existing.light->click();
        existing.toPage(1);
        need(says("Nothing to prepare") && says("Wallet · created automatically") && says("Work comes from the network"),
             "a Light Miner has nothing to prepare");
        existing.toPage(3);
        need(existing.text("pgn-first-run-recap-mode") == "Light Miner" && existing.text("pgn-first-run-recap-chain") == "Not needed" &&
             existing.text("pgn-first-run-recap-wallet") == "New, automatic", "its recap");
    }
}

void hardware()
{
    {
        Assistant a({}, {1380, 970}, true);
        need(bool(a.hardwareFound), "the search starts with the assistant, not on the last page");
        need(a.text("pgn-first-run-gpu").startsWith("Looking for your graphics card"), "while searching, it says so");
        FirstRunHardware found;
        found.graphicsCards = {QString::fromUtf8("NVIDIA GeForce RTX 4070 · 12 GB"), "NVIDIA GeForce RTX 3060"};
        found.processorThreads = 16;
        a.hardwareFound(found);
        need(a.text("pgn-first-run-gpu") == QString::fromUtf8("NVIDIA GeForce RTX 4070 · 12 GB"), "the card found is named");
        bool processor = false;
        for (const auto* label : a.card->findChildren<QLabel*>()) processor = processor || label->text() == QString::fromUtf8("Processor · 16 threads");
        need(processor, "the processor is counted");
    }
    {
        Assistant a({}, {1380, 970}, true);
        a.hardwareFound({});
        need(a.text("pgn-first-run-gpu") == "No compatible graphics card found", "no card: said plainly");
    }
    {
        Assistant a;
        a.toPage(3);
        need(a.autoMine->isChecked(), "automatic mining is offered, on");
        a.autoMine->click();
        need(!a.card->answers().autoMine, "and can be switched off");
        auto* every = a.card->findChild<QCheckBox*>("pgn-first-run-every-opening");
        need(every && !every->isChecked() && !a.card->answers().mineAtEveryOpening, "every opening: offered, off by default");
        every->click();
        need(a.card->answers().mineAtEveryOpening && !a.card->answers().autoMine, "every opening: its own choice, apart from this time");
    }
}

void finishing()
{
    Assistant a;
    a.light->click();
    a.toPage(2);
    a.type("Wizz_31");
    need(a.publish->isChecked(), "the typed name is ticked for publication by itself");
    a.toPage(3);
    a.next->click();
    a.next->click();  // a double click
    press(a.card, Qt::Key_Return);
    press(a.card, Qt::Key_Escape);
    need(a.answered == 1 && a.result == FirstRunResult::Completed, "Start Horizon answers exactly once");
    need(a.answers.role == HorizonRole::LightMiner && a.answers.name == "Wizz_31" && a.answers.publishName && a.answers.autoMine &&
         !a.answers.extraCorpusWanted && a.answers.existingCoreFolder.isEmpty(), "with exactly the chosen answers");
    need(a.card->finished() && !a.card->leaving(), "the card is finished");
    need(a.text("pgn-first-run-launch-title") == "Starting your Light Miner" && !a.shown(a.next) && !a.shown(a.back), "the starting screen takes over");
    const auto* thread = a.find<pgn::ui::LaunchThread>("pgn-first-run-launch-thread");
    using State = pgn::ui::LaunchThread::State;
    const auto shoot = [&](const char* name) { if (const auto folder = qEnvironmentVariable("PGN_SHOTS"); !folder.isEmpty()) a.window->grab().save(folder + "/" + name + ".png"); };
    need(thread->steps().size() == 5 && thread->steps()[0].state == State::Running, "nothing is checked before it is done");
    for (int i = 1; i < 5; ++i) need(thread->steps()[i].state == State::Pending && thread->steps()[i].says.startsWith("Pending"), "a step to come says Pending");
    shoot("depart-1");
    a.card->setLaunchStep("Building the interface");
    need(thread->steps()[0].state == State::Done && thread->steps()[1].state == State::Running && thread->steps()[2].state == State::Pending,
         "the choices are written, Horizon opens, the wallet is still to come");
    shoot("depart-2");
    settle();
    for (auto* widget : a.card->findChildren<QWidget*>())
        if (widget->isVisibleTo(a.card)) need(a.card->rect().contains(QRect(widget->mapTo(a.card, QPoint(0, 0)), widget->size())), "the starting screen fits");
    need(a.text("pgn-first-run-launch-detail") == "Building the interface", "it shows the real start steps");
    a.card->addLaunchNotice("Your name could not be saved. Choose it again from PROFILE.");
    need(a.shown(a.find<QLabel>("pgn-first-run-launch-notice")) && a.text("pgn-first-run-launch-notice").contains("PROFILE"), "and any problem");
    a.window->close();
    settle();
    need(a.window->isVisible() && a.answered == 1, "it stays until the main window replaces it");
}

// Closing before the end counts as finished: Horizon starts with the defaults.
void closing()
{
    {
        Assistant a;
        a.light->click();
        a.toPage(2);
        a.type("Wizz_31");  // ticked for publication by itself
        auto* close = a.find<QToolButton>("pgn-first-run-close");
        close->click();
        need(a.card->leaving() && a.answered == 0, "the cross asks first");
        need(a.text("pgn-first-run-leave-text").contains("will not come back") && a.text("pgn-first-run-leave-text").contains("Full Node"),
             "and says plainly what closing means");
        need(!a.shown(a.next) && !a.shown(a.back), "the page buttons step aside");
        a.find<QPushButton>("pgn-first-run-leave-stay")->click();
        need(!a.card->leaving() && a.card->page() == 2 && a.name->text() == "Wizz_31" && a.publish->isChecked() && a.shown(a.next),
             "Keep going returns to the same page, answers kept");
        press(a.card, Qt::Key_Escape);
        need(a.card->leaving(), "Esc asks the same question");
        press(a.card, Qt::Key_Escape);
        need(!a.card->leaving() && a.answered == 0, "Esc again keeps going");
        press(a.card, Qt::Key_Escape);
        press(a.card, Qt::Key_Return);
        need(!a.card->leaving() && a.answered == 0, "Enter on the question keeps going: the safe answer is the default");
        close->click();
        auto* leave = a.find<QPushButton>("pgn-first-run-leave");
        leave->click();
        leave->click();
        need(a.answered == 1 && a.result == FirstRunResult::Closed, "skipping answers once");
        need(a.answers.role == HorizonRole::FullNode && a.answers.name.isEmpty() && !a.answers.publishName && !a.answers.autoMine &&
             !a.answers.extraCorpusWanted, "a closed assistant gives the defaults, not the half-made choices");
        need(a.text("pgn-first-run-launch-title") == "Starting your Full Node", "Horizon starts, as a Full Node");
    }
    {
        // The window's own close button behaves the same: ask once, then skip.
        Assistant a;
        a.window->close();
        settle();
        need(a.window->isVisible() && a.card->leaving() && a.answered == 0, "closing the window asks, it does not quit");
        a.window->close();
        settle();
        need(a.window->isVisible() && a.answered == 1 && a.result == FirstRunResult::Closed, "closing again skips: nobody is trapped");
    }
}

// An installation already used (17 Dec 2026): the pages open on the choices already made.
void currentChoices()
{
    FirstRunAnswers light;
    light.role = HorizonRole::LightMiner;
    light.name = "Wizz_31";
    light.publishName = true;
    light.autoMine = false;
    {
        Assistant a({}, {1380, 970}, false, light);
        need(a.light->isChecked() && a.next->text() == "Continue as Light Miner", "a Light Miner opens on Light Miner");
        need(a.name->text() == "Wizz_31" && a.publish->isChecked() && !a.autoMine->isChecked(), "name, agreement and idle mining are shown");
        a.toPage(3);
        a.next->click();
        need(a.result == FirstRunResult::Completed && a.answers.role == HorizonRole::LightMiner && a.answers.name == "Wizz_31" &&
             a.answers.publishName && !a.answers.autoMine, "going through it gives the same choices");
    }
    {
        Assistant a({}, {1380, 970}, false, light);
        auto* close = a.find<QToolButton>("pgn-first-run-close");
        close->click();
        need(a.text("pgn-first-run-leave-text").contains("nothing is changed") && !a.text("pgn-first-run-leave-text").contains("Full Node"),
             "closing is announced as changing nothing");
        a.find<QPushButton>("pgn-first-run-leave")->click();
        need(a.result == FirstRunResult::Closed && a.answers.role == HorizonRole::LightMiner && !a.answers.autoMine, "and gives the current choices");
        need(a.text("pgn-first-run-launch-title") == "Starting your Light Miner", "the start names the real role");
    }
    {
        FirstRunAnswers node;
        node.name = "Ada";
        node.publishName = false;
        node.autoMine = true;
        node.extraCorpusWanted = true;
        node.extraCorpusFolder = "D:/corpus";
        pgn::app::FirstRunFindings found;
        found.walletFolder = "D:/Wallets";
        found.chainFolder = "D:/PGNCore/testnet";
        Assistant a(found, {1380, 970}, false, node);
        need(a.full->isChecked() && a.corpus->isChecked() && a.autoMine->isChecked(), "Full Node, corpus and mining are shown");
        need(a.name->text() == "Ada" && !a.publish->isChecked(), "a name kept on this computer is not ticked for publication");
        a.toPage(1);
        need(a.card->answers().extraCorpusFolder == "D:/corpus", "the corpus folder is kept");
        a.toPage(3);
        need(a.text("pgn-first-run-recap-wallet") == "Existing, reused", "the existing wallet is announced");
        a.name->setText("Ada L");
        need(!a.publish->isChecked(), "an earlier refusal to publish is respected");
    }
}

// After an update: over the main window, which goes on working behind.
void overTheMainWindow()
{
    QWidget main;
    main.resize(1200, 800);
    main.show();
    int worked = 0;
    QTimer work;
    QObject::connect(&work, &QTimer::timeout, &work, [&worked] { ++worked; });
    work.start(5);
    FirstRunContext context;
    context.current = FirstRunAnswers{};
    context.current->autoMine = true;
    auto* assistant = new FirstRunWindow(std::move(context), &main);
    int closed = 0;
    assistant->card()->onDone = [&](FirstRunResult result, FirstRunAnswers answers) {
        need(result == FirstRunResult::Closed && answers.autoMine, "closed with the mining as it is");
        ++closed;
        assistant->hide();
    };
    assistant->show();
    QEventLoop waiting;
    QTimer::singleShot(200, &waiting, &QEventLoop::quit);
    waiting.exec();
    need(assistant->isWindow() && assistant->isVisible() && main.isVisible() && worked > 3, "the window behind stays and works");
    assistant->close();
    need(assistant->isVisible() && !closed, "closing asks first");
    assistant->card()->findChild<QPushButton*>("pgn-first-run-leave")->click();
    need(closed == 1 && !assistant->isVisible() && main.isVisible(), "then only the assistant goes");
    assistant->show();
    need(main.close() && !main.isVisible(), "an open assistant never keeps Horizon from closing");
    need(assistant->close(), "nor the program from ending");
}

// Every page fits its card, at the smallest window Horizon allows and at the usual one.
void geometry()
{
    for (const QSize size : {QSize(800, 600), QSize(1024, 700), QSize(1380, 970)}) {
        pgn::app::FirstRunFindings found;
        found.home = "C:/Users/a-rather-long-user-name/AppData/Local/PGN";
        found.freeBytes = qint64(212) << 30;
        Assistant a(found, size);
        const auto where = " at " + std::to_string(size.width()) + "x" + std::to_string(size.height());
        need(a.window->rect().contains(a.card->geometry()), "the card is entirely inside the window" + where);
        need(a.card->width() <= FirstRunWindow::cardWidth && a.card->height() <= FirstRunWindow::cardHeight, "and never larger than designed");
        a.corpus->setChecked(true);
        a.nextFolder = "D:/A/Long/Folder/Name/For/An/Existing/PGNCore";
        for (int page = 0; page < pgn::ui::first_run::pageCount; ++page) {
            a.toPage(page);
            if (page == 1) a.find<QPushButton>("pgn-first-run-wallet-pick")->click();
            if (page == 2) {
                a.type(QString(48, 'W'));
                a.publish->setChecked(true);
            }
            settle();
            const auto on = where + ", page " + std::to_string(page + 1);
            const QRect inside = a.card->rect();
            for (auto* widget : a.card->findChildren<QWidget*>()) {
                if (!widget->isVisibleTo(a.card)) continue;
                const QRect placed(widget->mapTo(a.card, QPoint(0, 0)), widget->size());
                const auto who = (widget->objectName().isEmpty() ? std::string(widget->metaObject()->className()) : widget->objectName().toStdString());
                need(inside.contains(placed), who + " is cut off" + on);
                if (auto* label = qobject_cast<QLabel*>(widget); label && label->wordWrap() && !label->text().isEmpty())
                    need(label->height() + 1 >= label->heightForWidth(label->width()),
                         "text squeezed: \"" + label->text().left(40).toStdString() + "\"" + on);
            }
            need(a.shown(a.next) && a.next->width() >= 200 && a.next->height() >= 40, "the main button keeps its size" + on);
        }
        // The question and the starting screen fit too.
        a.find<QToolButton>("pgn-first-run-close")->click();
        settle();
        for (auto* widget : a.card->findChildren<QWidget*>())
            if (widget->isVisibleTo(a.card))
                need(a.card->rect().contains(QRect(widget->mapTo(a.card, QPoint(0, 0)), widget->size())), "the closing question fits" + where);
    }
}

void accessibility()
{
    Assistant a({}, {1380, 970}, true);
    int focusable = 0;
    for (auto* widget : a.window->findChildren<QWidget*>()) {
        if (widget->focusPolicy() == Qt::NoFocus) continue;
        ++focusable;
        const auto who = widget->objectName().isEmpty() ? std::string(widget->metaObject()->className()) : widget->objectName().toStdString();
        need(a.card->isAncestorOf(widget), who + ": Tab never leaves the card");
        need(!widget->accessibleName().trimmed().isEmpty(), who + " has an accessible name");
        // Qt gives an exclusive pair one Tab stop, on the chosen card; the arrows reach the other.
        need((widget->focusPolicy() & Qt::TabFocus) || (widget == a.light && !a.light->isChecked() && (a.full->focusPolicy() & Qt::TabFocus)),
             who + " is reachable with Tab");
    }
    need(focusable >= 12, "the controls are focusable: " + std::to_string(focusable));
    need(!a.card->accessibleName().isEmpty() && a.card->accessibleDescription() == "Step 1 of 4, Your role", "the card announces its step");
    a.toPage(2);
    need(a.card->accessibleDescription() == "Step 3 of 4, Your name" && a.dots->accessibleDescription() == "Your name", "and follows the pages");
    need(!a.full->accessibleDescription().isEmpty() && !a.light->accessibleDescription().isEmpty() && !a.corpus->accessibleDescription().isEmpty(),
         "each choice explains itself to a screen reader");
    // No text below 12 px anywhere in the card.
    for (auto* widget : a.card->findChildren<QWidget*>()) {
        const auto* label = qobject_cast<const QLabel*>(widget);
        const auto* button = qobject_cast<const QAbstractButton*>(widget);
        const bool text = (label && !label->text().isEmpty()) || (button && !button->text().isEmpty()) || qobject_cast<const QLineEdit*>(widget);
        if (!text) continue;
        widget->ensurePolished();
        const auto font = widget->font();
        const int pixels = font.pixelSize() > 0 ? font.pixelSize() : qRound(font.pointSizeF() * widget->logicalDpiY() / 72.0);
        need(pixels >= 12, std::string(widget->metaObject()->className()) + " uses a font of " + std::to_string(pixels) + " px");
    }
}

}  // namespace

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    if (argc > 1) qputenv("PGN_SHOTS", argv[1]);  // a folder for the pictures of the starting screen
    try {
        opening();
        roles();
            navigation();
        names();
        data();
        hardware();
        finishing();
        closing();
        currentChoices();
        overTheMainWindow();
        geometry();
        accessibility();
    } catch (const std::exception& error) {
        std::cerr << "first run overlay: FAILED after " << checks << " checks: " << error.what() << '\n';
        return 1;
    }
    if (failures) {
        std::cerr << "first run overlay: " << failures << " of " << checks << " checks FAILED" << std::endl;
        return 1;
    }
    std::cout << "first run overlay: " << checks << " checks passed" << std::endl;
    return 0;
}
