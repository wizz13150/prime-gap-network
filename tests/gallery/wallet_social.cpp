#include "scene.h"
#include "social_fixtures.h"
#include "wallet_fixtures.h"

#include "ui/wallet_address_edit.h"
#include "wallet_human.h"

#include <QPlainTextEdit>
#include <QTabWidget>
#include <QTemporaryDir>

namespace gallery {
namespace {

using namespace pgn;
using namespace pgn::ui;

Scene* show(QWidget* widget, QSize size)
{
    auto* scene = new Scene;
    auto* box = new QVBoxLayout(scene);
    box->setContentsMargins(0, 0, 0, 0);
    widget->setFixedSize(size);
    box->addWidget(widget);
    return scene;
}

Scene* sendButtonScene()
{
    auto* button = new WalletSendButton("Review payment…");
    button->setProperty("pgn_primary", true);
    auto* scene = show(button, {166, 35});
    scene->play([scene, button] {
        using Fact = WalletSendButton::Fact;
        const auto sign = [button] {
            button->setText("Signing…");
            button->setEnabled(false);
            button->tell(Fact::Signing);
        };
        sign();
        scene->later(800, [button] {
            button->setText("Sending…");
            button->tell(Fact::Sending);
        });
        scene->later(2250, [button] {
            button->setText("Review payment…");
            button->tell(Fact::Sent);
        });
        scene->later(3450, [button, sign] { button->forget(); sign(); });
        scene->later(4250, [button] {
            button->setText("Review payment…");
            button->tell(Fact::Refused);
            button->setEnabled(true);
        });
    }, 5950);
    return scene;
}

Scene* walletFlowScene(int number)
{
    auto* flow = new WalletFlowView("PGN");
    auto* scene = show(flow, flow->sizeHint());
    const auto core = std::make_shared<FakeCore>();
    auto clock = std::make_shared<QElapsedTimer>();
    clock->start();
    flow->setClock([scene, clock] { return 1000000 + clock->elapsed() / scene->speedFactor(); });
    core->immature = 0;
    const QString payment(64, 'c');
    const QString mine = human::address(60);
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    const auto read = [core, flow, payment] {
        WalletFlowModel::Reading reading;
        for (const auto& entry : core->entries) reading.entries.append(entry.toObject());
        reading.seen.insert(payment, core->relayed);
        reading.nameOf = [](const QString&) { return std::pair{QString("Robert"), 7}; };
        flow->setSums(core->trusted, core->immature);
        flow->read(std::move(reading));
    };
    const auto block = [core, read] { core->block(); read(); };
    if (number == 32) {
        addTrialReward(*core, mine, now, 63, 85714000000LL);
        addTrialReward(*core, mine, now, 99, RipeningGold);
        read();
        scene->play([scene, block] {
            scene->later(400, block);
            scene->later(2050, block);
        }, 4100);
    } else {
        read();
        scene->play([scene, core, read, block, payment, now] {
            core->entries.prepend(FakeCore::entry("send", -125000000000LL, human::address(1), now, 0, payment));
            core->trusted -= 125000000000LL;
            read();
            scene->later(1850, [core, read] { core->relayed = true; read(); });
            for (int i = 0; i < WalletFlowModel::PaymentDepth; ++i) scene->later(3800 + i * 1450, block);
        }, 13000);
    }
    return scene;
}

struct DemoWallet {
    FakeCore core;
    NetworkMetricsHub hub{[](int, auto done) { done({}, "Données de démonstration"); }};
    QString mine = human::address(60);
    qint64 now = QDateTime::currentSecsSinceEpoch();

    DemoWallet()
    {
        core.immature = 0;
        core.addresses = {QJsonObject{{"address", mine}, {"label", "Savings"}, {"amount", 0}, {"txids", QJsonArray{}}}};
    }
};

Scene* demoWalletScene(int number)
{
    const auto trial = std::make_shared<DemoWallet>();
    auto& core = trial->core;
    if (number == 31) {
        addTrialReward(core, trial->mine, trial->now, 100, RipeningGold);
    } else if (number == 33) {
        core.entries.append(FakeCore::entry("receive", 40 * Coin, trial->mine, trial->now - 60, 0, QString(64, 'a')));
        core.entries.append(FakeCore::entry("send", -125000000000LL, human::address(1), trial->now - 120, 2, QString(64, 'b')));
        core.entries.append(FakeCore::entry("receive", 32500000000LL, trial->mine, trial->now - 9000, 14, QString(64, 'd')));
    } else {
        for (int i = 0; i < 730; ++i) {
            const auto txid = QString::number(0xb0000 + i, 16).rightJustified(64, '2');
            core.entries.append(FakeCore::entry("receive", Coin, trial->mine, trial->now - i * 700, 300 + i, txid));
        }
    }
    auto* panel = trialWalletPanel(core, trial->hub);
    QObject::connect(panel, &QObject::destroyed, [trial] {});
    panel->chooseExport = [] { return QString{}; };
    if (number != 31) {
        auto* tabs = panel->findChild<QTabWidget*>(QString(), Qt::FindDirectChildrenOnly);
        for (int i = 0; i < tabs->count(); ++i) {
            if (tabs->tabText(i).startsWith("History")) { tabs->setCurrentIndex(i); break; }
        }
    }
    panel->refreshWallet();
    auto* scene = show(panel, {1100, 640});
    const auto block = [trial, panel] { trial->core.block(); panel->refreshWallet(); };
    if (number == 31) {
        scene->play([scene, block] { scene->later(450, block); }, 2650);
    } else if (number == 33) {
        scene->play([scene, block] {
            scene->later(450, block);
            scene->later(1900, block);
            scene->later(3350, block);
            scene->later(4800, block);
            scene->later(6250, block);
            scene->later(7700, block);
        }, 9200);
    } else {
        auto* card = static_cast<WalletExportCard*>(panel->findChild<QWidget*>("pgn-wallet-export-card"));
        scene->play([scene, card] {
            card->page(200);
            scene->later(550, [card] { card->page(400); });
            scene->later(1100, [card] { card->page(600); });
            scene->later(1650, [card] { card->writing(730); });
            scene->later(2200, [card] { card->saved("history.csv"); });
        }, 3500);
    }
    return scene;
}

Scene* earningsScene()
{
    auto* chart = new EarningsChart("PGN");
    auto* scene = show(chart, {900, 245});
    QList<wallet::EarnedBar> bars;
    const auto now = QDate::currentDate();
    for (int day = 12; day >= 0; --day) {
        const auto date = now.addDays(-day);
        const auto reward = trialRewardBlock(13 - day, day, rewards::Kind::Gold, (20 + day * 7 % 30) * Coin, {});
        bars.append({date, date, {{reward.awards.first().coin, 0, 6 * Coin}, {1, 0, 1}}});
    }
    chart->present(bars);
    bars.last().sum.coins[0] += 38 * Coin;
    ++bars.last().sum.rewards[0];
    scene->play([chart, bars] { chart->present(bars); }, EarningsChart::LandMs + 650);
    return scene;
}

Scene* requestScene()
{
    auto* table = walletTable({"Asked", "What it is for", "Amount · PGN", "State"}, {2});
    table->setStyleSheet(WalletPanelStyle());
    table->setRowCount(1);
    table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    auto* delegate = new WalletRequestDelegate({2}, table);
    table->setItemDelegate(delegate);
    auto* when = new QTableWidgetItem("Today");
    when->setData(WalletRequestDelegate::IdRole, 1);
    table->setItem(0, 0, when);
    table->setItem(0, 1, new QTableWidgetItem("Graphics card"));
    auto* sum = new QTableWidgetItem("40 PGN");
    table->setItem(0, 2, sum);
    auto* state = new QTableWidgetItem("Waiting");
    table->setItem(0, 3, state);
    delegate->follow();
    auto* scene = show(table, {900, 190});
    scene->play([scene, delegate, sum, state] {
        sum->setData(WalletRequestDelegate::PartRole, 1.);
        state->setText("Arrived, not in a block yet");
        delegate->follow();
        scene->later(1450, [delegate, sum, state] {
            sum->setData(WalletRequestDelegate::BlockRole, true);
            state->setText("Received");
            delegate->follow();
        });
    }, 3100);
    return scene;
}

Scene* contactScene()
{
    auto* form = new QWidget;
    form->setStyleSheet(WalletPanelStyle());
    auto* box = new QVBoxLayout(form);
    auto* field = new WalletAddressEdit;
    field->setPlaceholderText("Name of a contact, or PGN address");
    field->setReadOnly(true);
    box->addWidget(field);
    auto* status = walletLabel({});
    box->addWidget(status);
    auto* badge = field->addAction(QIcon(), QLineEdit::TrailingPosition);
    badge->setVisible(false);
    auto* scene = show(form, {620, 86});
    scene->play([scene, field, status, badge] {
        using Kind = WalletAddressEdit::Kind;
        // These display strings are synthetic and are never validated or used for a payment.
        const QString known = "tpgn1qdemonstration0000000abcdef";
        const QString twin = "tpgn1qdemonstration0000000azcdef";
        field->setText(known);
        field->tell(Kind::Known, badge, contactBadge("Robert", 7, 20));
        status->setText("Robert");
        scene->later(1500, [field, status, known, twin] {
            field->setText(twin);
            field->tell(Kind::Twin, {}, {}, known);
            status->setText("Looks like " + known);
        });
    }, 2900);
    return scene;
}

Scene* protectionScene()
{
    auto* group = new QWidget;
    group->setStyleSheet(WalletPanelStyle());
    auto* box = new QVBoxLayout(group);
    auto* chip = new WalletLockChip;
    chip->setProperty("walletRole", "chip");
    auto* copy = new WalletCopyPicture;
    using Lock = WalletLockChip::Lock;
    using Copy = WalletCopyPicture::State;
    chip->setText("Locked");
    chip->tell(Lock::Closed);
    box->addWidget(chip, 0, Qt::AlignLeft);
    box->addWidget(copy);
    auto* scene = show(group, {552, 120});
    scene->play([scene, chip, copy] {
        chip->setText("Unlocked");
        chip->tell(Lock::Open);
        scene->later(750, [chip] { chip->setText("Locked"); chip->tell(Lock::Closed); });
        scene->later(1550, [copy] { copy->tell(Copy::Writing); });
        scene->later(2500, [copy] { copy->tell(Copy::Checking); });
        scene->later(3300, [copy] { copy->tell(Copy::Saved); });
    }, 3800);
    return scene;
}

Scene* consoleScene()
{
    const auto trial = std::make_shared<ConsoleTrial>();
    auto* console = new WalletConsoleView(trial->request());
    auto* scene = show(console, {1000, 560});
    auto* method = console->findChild<QLineEdit*>("pgn-console-method");
    scene->play([scene, method, console, trial] {
        method->setText("getblockchaininfo");
        console->execute();
        scene->later(1200, [trial] { if (trial->reply) trial->accept(); });
        scene->later(2900, [method, console] { method->setText("getblokcount"); console->execute(); });
        scene->later(3600, [trial] { if (trial->reply) trial->reply({}, "Core RPC error (-32601): Method not found"); });
    }, 5400);
    return scene;
}

Scene* vanityScene()
{
    auto* found = new QWidget;
    auto [chance, letters, addresses, made] = trialVanity(found);
    auto* scene = show(found, {900, 170});
    chance->setValue(210);
    addresses->hideRow(0);
    scene->play([scene, chance, addresses, letters, made] {
        chance->glide(450);
        scene->later(850, [chance] { chance->glide(690); });
        scene->later(1750, [addresses, letters, made] { addresses->showRow(0); letters->light(made); });
    }, 3450);
    return scene;
}

Scene* socialScene(int number)
{
    const auto trial = std::make_shared<SocialTrial>();
    const auto dir = std::make_shared<QTemporaryDir>();
    auto* view = new SocialView(dir->filePath("drafts.json"), trial->services());
    // Keep the draft directory alive through the view's destructor.
    QObject::connect(view, &QObject::destroyed, [dir, trial] {});
    auto* scene = show(view, {1180, 620});
    if (number == 44) trial->said[trial->said.size() - 3].reactions = {{QStringLiteral("👍"), "Robert", "2", false}};
    view->setIdentity({QString(64, 'a'), trial->names.me});
    if (number == 45) {
        view->selectSection(social::Section::Miners);
        scene->play([scene, trial, view] {
            scene->later(500, [trial, view] { trial->ranking[2].second = 378; view->refresh(); });
        }, 2650);
    } else if (number == 44) {
        scene->play([scene, trial, view] {
            scene->later(500, [trial, view] {
                trial->said[trial->said.size() - 3].reactions = {
                    {QStringLiteral("👍"), "Robert", "3", true}, {QStringLiteral("🎉"), "Mart", "1", false}};
                view->refresh();
            });
        }, 1700);
    } else {
        scene->play([scene, trial, view] {
            scene->later(500, [trial, view] {
                trial->say(trial->names.robert, "Robert", "Block 977 just came in.");
                view->refresh();
            });
            scene->later(1350, [view] {
                view->findChild<QPlainTextEdit*>("pgn-social-draft-body-0")->setPlainText("Same here, all quiet.");
            });
            scene->later(1430, [view] {
                view->findChild<QPushButton*>("pgn-social-send-0")->click();
            });
            scene->later(2250, [trial, view] {
                if (!trial->sent) return;
                trial->say(trial->names.me, "Alex", "Same here, all quiet.");
                trial->said.last().createdUtc = QDateTime::currentDateTimeUtc();
                social::SendResult done;
                done.identity = trial->asked.identity;
                done.channel = trial->asked.channel;
                done.requestId = trial->asked.requestId;
                done.outcome = social::SendOutcome::Accepted;
                done.messageId = trial->said.last().id;
                trial->sent(done);
                view->refresh();
            });
        }, 3850);
    }
    return scene;
}

}  // namespace

Scene* walletSocialScene(int number)
{
    switch (number) {
    case 8: return sendButtonScene();
    case 9:
    case 32: return walletFlowScene(number);
    case 31:
    case 33:
    case 38: return demoWalletScene(number);
    case 34: return earningsScene();
    case 35: return requestScene();
    case 36: return contactScene();
    case 37: return protectionScene();
    case 39: return consoleScene();
    case 40: return vanityScene();
    case 43:
    case 44:
    case 45: return socialScene(number);
    default: return nullptr;
    }
}

}  // namespace gallery
