// The card of a first start in the main window (model 47A): every check comes from a real state, it covers no bar,
// takes no keyboard, closes by itself or with a click, and folds into one line when a step takes long.
#include "ui/first_start_card.h"

#include <QApplication>
#include <QFrame>
#include <QImage>
#include <QLineEdit>
#include <QPushButton>
#include <QSettings>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QThread>
#include <QVBoxLayout>
#include <QProxyStyle>
#include <iostream>

using namespace pgn::ui;
using State = LaunchThread::State;
static int failed = 0;
static void check(bool ok, const char* what) { if (!ok) { ++failed; std::cout << "FAIL " << what << std::endl; } }
struct Quiet : QProxyStyle {
    static inline bool on = false;
    int styleHint(StyleHint h, const QStyleOption* o, const QWidget* w, QStyleHintReturn* d) const override
    { return h == SH_Widget_Animation_Duration ? (on ? 0 : 200) : QProxyStyle::styleHint(h, o, w, d); }
};
struct Paints : QObject { int count{}; bool eventFilter(QObject*, QEvent* e) override { count += e->type() == QEvent::Paint; return false; } };

// The main window as the card knows it: the names of the real widgets, and the properties they publish.
struct Horizon : QWidget {
    QStackedWidget* work = new QStackedWidget;
    QFrame *top = new QFrame, *footer = new QFrame;
    QPushButton* wallet = new QPushButton("WALLET", top);
    QPushButton* profile = new QPushButton("PROFILE", top);
    QLabel* status = new QLabel("NETWORK · CONNECTING", footer);
    QWidget *canvas = new QWidget, *rail = new QWidget, *walletPage = new QWidget;
    QLineEdit* typing = new QLineEdit;
    QTabWidget *tabs = new QTabWidget, *low = new QTabWidget;
    Horizon()
    {
        resize(1380, 900);
        setStyleSheet("Horizon,QWidget{background:#010b10;color:#8fc4cc;}");
        auto* box = new QVBoxLayout(this);
        box->setContentsMargins(0, 0, 0, 0);
        box->setSpacing(0);
        top->setFixedHeight(43);
        footer->setFixedHeight(34);
        wallet->setObjectName("pgn-primary-wallet-tab");
        profile->setObjectName("pgn-public-profile");
        profile->move(200, 0);
        status->setObjectName("pgn-global-network-status");
        status->resize(600, 30);
        auto* page = new QWidget;
        auto* column = new QVBoxLayout(page);
        column->addWidget(typing);
        column->addWidget(canvas, 1);
        rail->setObjectName("pgn-ticket-progress-rail");
        rail->setFixedHeight(90);
        rail->setStyleSheet("background:#0a2830;");
        column->addWidget(rail);
        tabs->addTab(page, "01 MINING");
        tabs->addTab(new QWidget, "02 NETWORK");
        work->addWidget(tabs);
        low->setTabPosition(QTabWidget::South);  // a bar exactly where the card goes
        low->addTab(walletPage, "ACCOUNT");
        for (int i = 0; i < 9; ++i) low->addTab(new QWidget, QStringLiteral("A LONG NAME OF A TAB %1").arg(i));
        walletPage->setObjectName("pgn-wallet-account");
        work->addWidget(low);
        box->addWidget(top);
        box->addWidget(work, 1);
        box->addWidget(footer);
    }
};

int main(int argc, char** argv)
{
    QApplication app(argc, argv);
    app.setStyle(new Quiet);
    const QString folder = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QString();
    const auto pass = [&](int ms) { QElapsedTimer t; t.start(); while (t.elapsed() < ms) { app.processEvents(); QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete); QThread::msleep(1); } };
    QTemporaryDir home;
    QSettings settings(home.filePath("h.ini"), QSettings::IniFormat);
    FirstStartCard::ReadMs = 100000;  // the test reads when it wants
    FirstStartCard::SureMs = 0;
    FirstStartCard::GoodbyeMs = 1200;

    Horizon h;
    const auto read = [&] { return readFirstStart(&h, h.canvas, h.walletPage, true, settings); };
    const auto open = [&] { return QPointer<FirstStartCard>(new FirstStartCard(h.work, true, read)); };
    const auto shoot = [&](const char* name) { if (!folder.isEmpty()) h.grab().save(folder + "/" + name + ".png"); };
    settings.setValue(pgn::app::first_run_key::autoMinePending, true);
    settings.setValue("public/profileName", "Alex");
    h.show();
    h.typing->setFocus();
    pass(30);
    auto card = open();
    check(card->isHidden(), "the card shows before it read anything");
    card->look();
    auto steps = card->thread()->steps();
    check(card->isVisible() && steps.size() == 4, "the card did not come");
    check(steps[0].state == State::Running && steps[1].state == State::Running && steps[2].state == State::Done && steps[2].says == "Alex" && steps[3].state == State::Running,
          "a step is checked without its fact");
    for (int i = 0; i < 4; ++i) check(!card->thread()->check(i)->moving(), "the first reading moved");
    const auto placed = [&](QWidget* w) { return QRect(w->mapTo(&h, QPoint(0, 0)), w->size()); };
    const auto clear = [&] { const auto r = placed(card); return !r.intersects(placed(h.top)) && !r.intersects(placed(h.footer)) && !r.intersects(placed(h.rail)) && !r.intersects(placed(h.tabs->tabBar())); };
    check(clear(), "the card covers a bar");
    check(h.focusWidget() == h.typing, "the card took the keyboard");
    for (auto* w : card->findChildren<QWidget*>()) check(w->focusPolicy() == Qt::NoFocus, "a part of the card can take the keyboard");

    // The node answers.
    h.status->setText("GOLD TESTNET · CHAIN HEIGHT 976 · UP TO DATE");
    h.wallet->setProperty("pgn_core_online", true);
    card->look();
    check(card->thread()->steps()[0].state == State::Done && card->thread()->steps()[0].says == "976 blocks checked", "the node joined and nothing says it");
    auto* drawn = card->thread()->check(0);
    check(drawn->moving() && !card->thread()->check(1)->moving(), "the check of the node is not drawn alone");
    drawn->hold(140); shoot("carte-1-noeud");
    drawn->hold(380); shoot("carte-2-fil");
    drawn->finish();
    // The wallet gives its address, then the card searches.
    h.profile->setProperty("pgn_public_audit_address", "tpgn1qexample");
    card->look();
    check(card->thread()->steps()[1].state == State::Done && card->thread()->steps()[3].state == State::Running, "the wallet is open and nothing says it");
    card->thread()->check(1)->finish();
    settings.remove(pgn::app::first_run_key::autoMinePending);
    h.canvas->setProperty("pgn_network_desired_on", true);
    h.canvas->setProperty("pgn_managed_source_device", "GPU-1");
    h.canvas->setProperty("pgn_card_names", QJsonObject{{"gpu-1", "NVIDIA GeForce RTX 3090"}});
    h.canvas->setProperty("pgn_worker_stream_phase", "Starting");
    card->look();
    check(card->thread()->steps()[3].state == State::Running && card->thread()->steps()[3].says == "Starting RTX 3090…", "a card that starts is not a card that searches");
    shoot("carte-3-minage");
    Paints paints;
    card->installEventFilter(&paints);
    card->thread()->installEventFilter(&paints);
    pass(60);
    paints.count = 0;
    for (int i = 0; i < 20; ++i) { card->look(); pass(50); }
    check(paints.count == 0, "painted at rest");
    h.canvas->setProperty("pgn_worker_stream_phase", "Searching");
    card->look();
    check(card->thread()->steps()[3].says == "RTX 3090 is searching", "mining works and nothing says it");
    pass(560);
    std::cout << "one check: " << paints.count << " paints";
    {
        QImage image(card->thread()->size(), QImage::Format_ARGB32_Premultiplied);
        QElapsedTimer t; t.start();
        for (int i = 0; i < 300; ++i) card->thread()->render(&image);
        std::cout << ", " << t.nsecsElapsed() / 300 / 1000 << " us each" << std::endl;
    }
    pass(1000);
    check(!card, "the card stayed after the last check");
    FirstStartCard::GoodbyeMs = 150;

    // A tab bar at the bottom: no room there. A narrow window: none either. Then it comes back.
    settings.setValue(pgn::app::first_run_key::autoMinePending, true);
    h.canvas->setProperty("pgn_network_desired_on", false);
    card = open(); card->look();
    check(card->isVisible(), "a second card for the test");
    h.work->setCurrentIndex(1); pass(20); check(card->isHidden(), "the card covers a bar of tabs");
    h.work->setCurrentIndex(0); pass(20); check(card->isVisible() && clear(), "the card did not come back");
    h.resize(1000, 560); pass(20); check(card->isHidden() || clear(), "the card covers a bar in a small window");
    h.resize(1380, 900); pass(20); check(card->isVisible() && clear(), "the card did not follow the window");

    // A step that does not succeed: the card folds and names it.
    FirstStartCard::FoldMs = 1;
    h.canvas->setProperty("pgn_local_runtime_stage", "gpu_unavailable");
    h.canvas->setProperty("pgn_local_runtime_status", "No compatible NVIDIA GPU");
    card->look(); pass(10); card->look();
    check(card->folded() && card->height() < 60 && card->findChild<QLabel*>("pgn-first-start-title")->text() == "Mining · No compatible NVIDIA GPU", "the step that failed is not named");
    shoot("carte-4-repliee");
    pass(400); check(card && card->isVisible(), "the failed step was forgotten");
    // A click closes it, for good.
    h.typing->setFocus();
    const QPointF spot(60, 20);
    QMouseEvent press(QEvent::MouseButtonPress, spot, card->mapToGlobal(spot), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier), release(QEvent::MouseButtonRelease, spot, card->mapToGlobal(spot), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(card, &press); QApplication::sendEvent(card, &release);
    pass(20); check(!card && h.focusWidget() == h.typing, "a click did not close the card, or took the keyboard");

    // Mining left off on purpose, no name: both are answers. But "off" is not believed at once.
    FirstStartCard::FoldMs = 90000;
    settings.remove(pgn::app::first_run_key::autoMinePending);
    settings.remove("public/profileName");
    FirstStartCard::SureMs = 80;
    card = open(); card->look();
    check(card->thread()->steps()[3].state == State::Running, "off was believed between a request and its start");
    pass(100); card->look();
    check(card->thread()->steps()[3].state == State::Done && card->thread()->steps()[3].says.startsWith("Off"), "mining left off is an answer");
    check(card->thread()->steps()[2].state == State::Done, "no name is an answer");
    pass(300); check(!card, "the card stayed although everything is answered");

    // Less animations, or a hidden window: the checks are simply there.
    FirstStartCard::SureMs = 0;
    h.wallet->setProperty("pgn_core_online", false);
    Quiet::on = true;
    card = open(); card->look();
    h.wallet->setProperty("pgn_core_online", true); card->look();
    check(card->thread()->steps()[0].state == State::Done && !card->thread()->check(0)->moving(), "moved although animations are off");
    std::cout << (failed ? "FAILED first start card" : "PASS first start card") << std::endl;
    return failed ? 1 : 0;
}
