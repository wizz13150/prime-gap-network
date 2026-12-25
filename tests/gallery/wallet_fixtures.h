#pragma once

#include "ui/network_metrics_view.h"
#include "ui/vanity_motion.h"
#include "ui/wallet_account_panel.h"
#include "ui/wallet_console_view.h"
#include "../wallet_fake.h"

#include <QLineEdit>

namespace gallery {

inline constexpr qint64 Coin = 10000000000LL;
inline constexpr qint64 RipeningGold = 388571400000LL;

inline pgn::ui::WalletAccountPanel* trialWalletPanel(FakeCore& core, pgn::ui::NetworkMetricsHub& hub,
                                                   std::function<bool()> ready = [] { return true; })
{
    return new pgn::ui::WalletAccountPanel(core.request(), std::move(ready), &hub, true, false, nullptr);
}

inline void addTrialReward(FakeCore& core, const QString& address, qint64 now, int confirmations, qint64 amount)
{
    const auto txid = QString::number(0xa000 + core.entries.size(), 16).rightJustified(64, '1');
    core.entries.append(FakeCore::entry("immature", amount, address, now - confirmations * 540, confirmations, txid));
    core.immature += amount;
}

inline pgn::ui::rewards::BlockRewards trialRewardBlock(int height, int daysAgo, pgn::ui::rewards::Kind kind,
                                                       qint64 amount, const QString& script)
{
    using namespace pgn::ui::rewards;
    BlockRewards block;
    block.height = height;
    block.hash = QString::number(height, 16).rightJustified(64, '0');
    block.time = QDateTime(QDate::currentDate().addDays(-daysAgo), QTime(0, 1)).toSecsSinceEpoch();
    block.gold = kind == Kind::Gold;
    Award award;
    award.height = height;
    award.block = block.hash;
    award.time = block.time;
    award.kind = kind;
    award.coin = amount;
    award.owner = script;
    award.request = QString::number(height);
    block.awards.append(award);
    return block;
}

struct ConsoleTrial {
    pgn::ui::WalletConsoleView::Reply reply;

    pgn::ui::WalletConsoleView::Request request()
    {
        return [this](QString, QByteArray, bool, auto done) { reply = std::move(done); };
    }

    void accept()
    {
        reply("{\"result\":{\"chain\":\"test\",\"blocks\":977,\"headers\":977,\"verificationprogress\":1,\"warnings\":\"\"},\"error\":null,\"id\":\"1\"}", {});
    }
};

struct VanityTrial {
    pgn::ui::VanityChanceBar* chance;
    pgn::ui::VanityAddressDelegate* letters;
    QTableWidget* addresses;
    QString made;
};

inline VanityTrial trialVanity(QWidget* parent)
{
    using namespace pgn::ui;
    auto* stack = new QVBoxLayout(parent);
    auto* chance = new VanityChanceBar;
    chance->setObjectName("pgn-vanity-chance");
    chance->setRange(0, 1000);
    chance->setFormat("%p% chance so far");
    chance->setFixedHeight(22);
    chance->setStyleSheet("QProgressBar{background:#0d303a;color:#e3ffff;border:1px solid #2b6570;border-radius:5px;text-align:center;font-size:12px;font-weight:600;}QProgressBar::chunk{background:#207d73;border-radius:4px;}");
    stack->addWidget(chance);
    auto* addresses = walletTable({"", "Address", "Pattern"}, {});
    auto* letters = new VanityAddressDelegate(addresses);
    addresses->setItemDelegateForColumn(1, letters);
    addresses->setColumnWidth(1, 520);
    addresses->setRowCount(1);
    const QString made = "tpgn1qalex7v2m5x9d4h6t0r8s2w5y7u9p3a6e4c1z0j";
    auto* item = new QTableWidgetItem(made);
    item->setData(VanityAddressDelegate::FixedLength, 6);
    item->setData(VanityAddressDelegate::StartLength, 4);
    item->setData(VanityAddressDelegate::EndLength, 0);
    addresses->setItem(0, 1, item);
    addresses->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Fixed);
    addresses->setColumnWidth(1, 520);
    stack->addWidget(addresses);
    return {chance, letters, addresses, made};
}

}  // namespace gallery
