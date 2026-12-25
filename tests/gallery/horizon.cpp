#include "gallery/scene.h"
#include "gallery/horizon_fixtures.h"

#include "ui/first_start_card.h"
#include "ui/horizon_role_selector.h"
#include "ui/render/mining_status_button.h"
#include "ui/render/update_button.h"

#include <QPointer>
#include <QVBoxLayout>

namespace gallery {
namespace {

Scene* primaryTabs()
{
    auto* scene = new Scene;
    auto* layout = new QVBoxLayout(scene);
    auto* bar = new QFrame(scene);
    const PrimaryTabsFixture tabs(bar);
    auto* mining = new MiningStatusButton(QStringLiteral("PGN\nPRIME GAP SEARCH"), bar);
    mining->setFixedSize(172, 33);
    mining->setCheckable(true);
    mining->setChecked(true);
    mining->present({MiningCardState("gpu0", "RTX 3090", true)});
    tabs.row->insertWidget(0, mining);
    layout->addWidget(bar);
    tabs.online(false);
    tabs.unread(0);
    scene->play([scene, tabs] {
        tabs.online(true);
        scene->later(1000, [tabs] { tabs.unread(1); });
    }, 2150);
    return scene;
}

Scene* networkLevel()
{
    auto* scene = new Scene;
    auto* layout = new QVBoxLayout(scene);
    auto* label = new pgn::ui::HorizonGatewayLabel(scene);
    label->setContentsMargins(26, 0, 6, 0);
    label->setAttribute(Qt::WA_Hover);
    layout->addWidget(label);
    const auto setLevel = [label](const QString& state) {
        const auto word = pgn::ui::networkIndexWord({{"state", state}});
        label->setStyleSheet(QStringLiteral("QLabel{color:%1;font:600 12px 'Segoe UI';}").arg(word.color));
        label->setState(state, word.label);
    };
    setLevel(QStringLiteral("fluid"));
    scene->play([scene, setLevel] {
        setLevel(QStringLiteral("busy"));
        scene->later(650, [setLevel] { setLevel(QStringLiteral("saturated")); });
        scene->later(1300, [setLevel] { setLevel(QStringLiteral("fluid")); });
    }, 2000);
    return scene;
}

Scene* updates()
{
    auto* scene = new Scene;
    auto* layout = new QVBoxLayout(scene);
    auto* footer = new QFrame(scene);
    footer->setObjectName("galleryUpdateFooter");
    footer->setStyleSheet(
        "QFrame#galleryUpdateFooter{background:#071820;}"
        "QToolButton{font-family:'Segoe UI';font-size:12px;color:#a6c1c8;background:#0c2028;"
        "border:1px solid #20414d;border-radius:5px;padding:4px 7px;}"
        "QToolButton[state=download]{color:#e8fffb;}"
        "QToolButton[state=ready]{color:#69efc5;border-color:#69efc5;}");
    layout->addWidget(footer);
    auto* row = new QHBoxLayout(footer);
    auto* button = new pgn::ui::UpdateButton(footer);
    button->setObjectName("pgn-component-update-status");
    row->addWidget(button);
    button->say(QStringLiteral("Updates · not checked"), QStringLiteral("unknown"));
    button->setFixedWidth(button->sizeHint().width() - button->fontMetrics().horizontalAdvance(button->text()) +
                          button->fontMetrics().horizontalAdvance(QStringLiteral("Updates · ready to install")));
    scene->play([scene, button] {
        button->say(QStringLiteral("Updates · checking"), QStringLiteral("checking"));
        for (int i = 0; i <= 4; ++i) {
            scene->later(1350 + 300 * i, [button, i] {
                button->say(QStringLiteral("Updates · %1 of 8.0 MB").arg(2. * i, 0, 'f', 1), QStringLiteral("download"), i / 4.);
            });
        }
        scene->later(2850, [button] { button->say(QStringLiteral("Updates · ready to install"), QStringLiteral("ready"), 1.); });
    }, 3300);
    return scene;
}

Scene* trayCard()
{
    auto* scene = new Scene;
    auto* layout = new QVBoxLayout(scene);
    auto* card = new pgn::ui::HorizonTrayCard;
    card->setParent(scene, Qt::Widget);
    card->setMark(QPixmap(QStringLiteral(":/frontier/app-icon.png")));
    card->setState(traySample(976, 8, 2412, .45));
    layout->addWidget(card);
    scene->play([scene, card] {
        card->setState(traySample(977, 8, 2412, .75));
        scene->later(1200, [card] { card->setState(traySample(977, 9, 2412, .97)); });
        scene->later(2400, [card] { card->setState(traySample(977, 9, 2418, .04)); });
    }, 3250);
    return scene;
}

Scene* firstStart()
{
    auto* scene = new Scene;
    auto* layout = new QVBoxLayout(scene);
    auto* work = new QStackedWidget(scene);
    work->setFixedSize(475, 260);
    layout->addWidget(work);
    auto* page = new QWidget;
    work->addWidget(page);
    auto* walletTab = new QWidget(page);
    walletTab->setObjectName("pgn-primary-wallet-tab");
    auto* status = new QLabel(QStringLiteral("NETWORK · CONNECTING"), page);
    status->setObjectName("pgn-global-network-status");
    auto* account = new QWidget(page);
    account->setObjectName("pgn-wallet-account");
    auto* canvas = new QWidget(page);
    walletTab->hide();
    status->hide();
    account->hide();
    canvas->hide();
    QSettings settings;
    settings.setValue(pgn::app::first_run_key::autoMinePending, true);
    settings.setValue("public/profileName", QStringLiteral("MinerDemo"));
    auto* card = new pgn::ui::FirstStartCard(work, true, [scene, canvas, account] {
        const QSettings settings;
        return pgn::ui::readFirstStart(scene, canvas, account, true, settings);
    });
    const QPointer<pgn::ui::FirstStartCard> guard(card);
    scene->play([=] {
        if (guard) guard->look();
        scene->later(500, [=] {
            walletTab->setProperty("pgn_core_online", true);
            status->setText(QStringLiteral("NETWORK · CHAIN HEIGHT 977"));
            if (guard) guard->look();
        });
        scene->later(1150, [=] {
            account->setProperty("pgn_wallet_account_observed", true);
            if (guard) guard->look();
        });
        scene->later(1800, [=] {
            canvas->setProperty("pgn_network_desired_on", true);
            canvas->setProperty("pgn_worker_stream_phase", QStringLiteral("Searching"));
            if (guard) guard->look();
        });
    }, 2600);
    return scene;
}

}  // namespace

Scene* horizonScene(int number)
{
    switch (number) {
    case 10: return primaryTabs();
    case 11: return networkLevel();
    case 12: return updates();
    case 46: return trayCard();
    case 47: return firstStart();
    default: return nullptr;
    }
}

}  // namespace gallery
