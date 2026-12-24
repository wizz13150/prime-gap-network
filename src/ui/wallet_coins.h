#pragma once
#include "ui/wallet_widgets.h"
#include "wallet/address_book.h"
#include "wallet/exact_rpc_money.h"
#include <QDialog>
#include <QJsonArray>
#include <QJsonObject>
#include <functional>

// The coins of a PGN Core wallet, to choose by hand which ones pay. PGN Core chooses well by itself: this is for whoever
// wants to keep two sources of coins apart, or to join small ones on a quiet day.
namespace pgn::ui {
struct WalletCoin {
    QString txid, address, label;
    int out{};
    qint64 amount{}, confirmations{};
    QString id() const { return txid + ':' + QString::number(out); }
};
inline QList<WalletCoin> walletCoins(const QJsonArray& rows)
{
    QList<WalletCoin> coins;
    for (const auto& value : rows) {
        const auto row = value.toObject();
        const auto amount = wallet::exactAtomicField(row, "amount");
        // A coin this wallet cannot sign for, or that Core says is not safe to spend yet, is not offered.
        if (!amount || *amount <= 0 || row.value("txid").toString().size() != 64 || !row.value("spendable").toBool(true) || !row.value("safe").toBool(true)) continue;
        coins.append({row.value("txid").toString(), row.value("address").toString(), row.value("label").toString(), row.value("vout").toInt(), *amount, row.value("confirmations").toInteger()});
    }
    std::ranges::stable_sort(coins, std::greater{}, &WalletCoin::amount);
    return coins;
}
class WalletCoinsDialog final : public QDialog {
public:
    std::function<void(const QList<WalletCoin>&)> onChosen; // none: PGN Core chooses again
    WalletCoinsDialog(const QList<WalletCoin>& coins, const QSet<QString>& chosen, const QString& unit, const wallet::AddressBook& book, QWidget* parent)
        : QDialog(parent), coins_(coins), unit_(unit)
    {
        setObjectName("pgn-wallet-coins");
        setWindowTitle("Choose the coins that pay");
        setStyleSheet("QDialog{background:#04161b;}" + WalletPanelStyle());
        setModal(true);
        resize(760, 480);
        auto* box = new QVBoxLayout(this);
        box->setContentsMargins(20, 16, 20, 16);
        box->setSpacing(10);
        box->addWidget(walletLabel("The payment takes only the coins you tick, whole; what is left comes back to you as one new coin. Tick none to let PGN Core choose."));
        table_ = walletTable({"Amount \u00b7 " + unit_, "Received on", "Age"}, {0});
        table_->setObjectName("pgn-wallet-coins-table");
        table_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
        table_->setRowCount(int(coins_.size()));
        for (int i = 0; i < coins_.size(); ++i) {
            const auto& coin = coins_[i];
            const auto name = book.nameOf(coin.address).isEmpty() ? coin.label : book.nameOf(coin.address);
            const QStringList cells{wallet::formatAtomicPgn(coin.amount), name.isEmpty() ? coin.address : name + " \u00b7 " + coin.address,
                                    coin.confirmations ? QString("%1 confirmation%2").arg(coin.confirmations).arg(coin.confirmations == 1 ? "" : "s") : QString("Not in a block yet")};
            for (int column = 0; column < cells.size(); ++column) {
                auto* item = new QTableWidgetItem(cells[column]);
                item->setToolTip(plainTip(cells[column] + "\nTransaction " + coin.id()));
                if (column == 0) {
                    item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
                    item->setCheckState(chosen.contains(coin.id()) ? Qt::Checked : Qt::Unchecked);
                    item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
                }
                table_->setItem(i, column, item);
            }
        }
        box->addWidget(table_, 1);
        origin_ = walletLabel({}, "quiet");
        origin_->setObjectName("pgn-wallet-coins-origin");
        origin_->setTextInteractionFlags(Qt::TextSelectableByMouse);
        box->addWidget(origin_);
        connect(table_, &QTableWidget::currentCellChanged, this, [this](int row) { origin_->setText(row < 0 ? QString() : "Transaction " + coins_[row].txid + ", output " + QString::number(coins_[row].out)); });
        auto* line = new QHBoxLayout;
        sum_ = walletLabel({}, "value");
        sum_->setObjectName("pgn-wallet-coins-sum");
        line->addWidget(sum_, 1);
        auto* none = new QPushButton("Untick all");
        none->setObjectName("pgn-wallet-coins-none");
        auto* cancel = new QPushButton("Cancel");
        use_ = new QPushButton;
        use_->setObjectName("pgn-wallet-coins-use");
        use_->setProperty("pgn_primary", true);
        use_->setDefault(true);
        for (auto* button : {none, cancel, use_}) line->addWidget(button);
        box->addLayout(line);
        connect(table_, &QTableWidget::itemChanged, this, [this] { present(); });
        // A click anywhere on the line ticks it; the box itself has already done so.
        connect(table_, &QTableWidget::cellClicked, this, [this](int row, int column) { if (column) toggle(row); });
        connect(none, &QPushButton::clicked, this, [this] { for (int i = 0; i < table_->rowCount(); ++i) table_->item(i, 0)->setCheckState(Qt::Unchecked); });
        connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
        connect(use_, &QPushButton::clicked, this, [this] { const auto picked = ticked(); accept(); if (onChosen) onChosen(picked); });
        present();
        table_->setFocus();
        if (table_->rowCount()) table_->setCurrentCell(0, 0);
    }

private:
    void toggle(int row) { auto* item = table_->item(row, 0); item->setCheckState(item->checkState() == Qt::Checked ? Qt::Unchecked : Qt::Checked); }
    QList<WalletCoin> ticked() const
    {
        QList<WalletCoin> picked;
        for (int i = 0; i < table_->rowCount(); ++i) if (table_->item(i, 0)->checkState() == Qt::Checked) picked.append(coins_[i]);
        return picked;
    }
    void present()
    {
        qint64 sum = 0;
        const auto picked = ticked();
        for (const auto& coin : picked) sum += coin.amount;
        sum_->setText(picked.isEmpty() ? QString("%1 coins. PGN Core chooses.").arg(coins_.size()) : QString("%1 of %2 coins: %3 %4").arg(picked.size()).arg(coins_.size()).arg(shownMoney(wallet::formatAtomicPgn(sum, true)), unit_));
        use_->setText(picked.isEmpty() ? "Let PGN Core choose" : picked.size() == 1 ? QString("Use this coin") : QString("Use these %1 coins").arg(picked.size()));
    }
    const QList<WalletCoin> coins_;
    const QString unit_;
    QTableWidget* table_{};
    QLabel *sum_{}, *origin_{};
    QPushButton* use_{};
};
}
