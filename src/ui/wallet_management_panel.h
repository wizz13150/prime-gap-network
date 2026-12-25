#pragma once
#include "wallet/wallet_manager.h"
#include "wallet/setup_selection.h"
#include <QWidget>
#include <functional>
class QBoxLayout;class QLabel;class QTableWidget;class QTextEdit;class QPushButton;class QToolButton;class QLineEdit;class QCheckBox;class QSpinBox;
namespace pgn::ui {
class WalletListMotion;
class WalletBalanceChart;
class WalletManagementPanel final:public QWidget {
public:
 explicit WalletManagementPanel(pgn::wallet::WalletManager*,QWidget* parent=nullptr,const QString& genesis={});
 void present(const QString& network,const QString& dataDirectory,bool configured,bool pending=false,const QString& pendingDirectory={},const QString& savedWallet={},bool walletDisabled=false,const QString& walletDirectory={});
 void refresh();
 void setChainBootstrapStatus(const QString&,bool);
 void showConnectionIssue(const QString& reason);
 void finishSetup(const QString& error={});
 // First Full Node start with nothing to open: does what "Create node and wallet" does with the
 // suggested folder and wallet name, so nobody has to click to get a working node. False if the
 // panel is not in that first-setup state (configured, busy, or custom network settings).
 bool createSuggested();
 QString setupError()const{return setupError_;}
 std::optional<pgn::wallet::ExistingCoreNetworkSelection> existingNetworkSettings() const;
 std::function<void(const pgn::wallet::WalletSetupSelection&)> onApplySetup;
 std::function<void()> onCancelChange;
 std::function<void()> onComponents;
 // Back up wallet…, for a wallet open in Core. Without it the button stays hidden.
 std::function<void(const QString& wallet)> onBackup;
 std::function<QString(const QString& wallet)> lastBackup;
 std::function<QString()> chooseBackup;                         // the file to restore; replaced in the tests
 std::function<QString(const QString& suggested)> nameRestored; // empty: the user gave up
 void setMiningWalletPresent(bool);
 void setDefaultMiningMain(bool);
 void setMiningWalletDetails(const QString& address, bool displayed, std::optional<qint64> available = {},
                             std::optional<qint64> immature = {}, const QString& lastOperation = {},
                             std::optional<qint64> pending = {});
 void setMiningWalletActivity(const QJsonArray& transactions, const QJsonArray& balanceHistory = {});
 void showCoreSettings();
 std::function<void()> onShowMiningWallet;
 std::function<void()> onShowCoreWallet;
 std::function<void()> onChainBootstrap;
protected:
 void resizeEvent(QResizeEvent*) override;
private:
 void updateSetupActions();
 QJsonObject chosenRow()const;
 QString chosenWallet()const;
 void confirmRemove();
 void updateWalletActions();
 void showWalletMenu(const QPoint&);
 QBoxLayout *walletLayout_{},*detailBody_{};
 QWidget *coreSettings_{},*bootstrapGroup_{},*detail_{};
 QToolButton* coreDisclosure_{};
 WalletListMotion *starMotion_{},*rowMotion_{};
 WalletBalanceChart* balanceChart_{};
 pgn::wallet::WalletManager* manager_{};
 QLabel *location_{},*message_{},*openBalance_{},*openUnavailable_{},
        *detailName_{},*detailAvailable_{},*detailImmature_{},*detailAsOf_{},*detailKind_{},
        *detailFolder_{},*detailBackup_{},*detailUsage_{},*closeReason_{},*removeReason_{};
 QLabel *activityDates_[3]{},*activityDirections_[3]{},*activityAmounts_[3]{};
 QLabel* noActivity_{};
 QTextEdit* detailAddress_{};
 QPushButton* bootstrap_{};QLabel* bootstrapStatus_{};
 QTableWidget* wallets_{};
 QToolButton *more_{},*open_{};
 QWidget* options_{};
 QPushButton *configure_{},*cancelChange_{},*reload_{},*create_{},*load_{},*select_{},*close_{},
             *setMain_{},*remove_{},*backup_{},*copyAddress_{};
 QWidget *setupFields_{};QLineEdit *directory_{},*setupWallet_{};QPushButton *applySetup_{},*existingSetup_{};
 QCheckBox *preserveNetwork_{},*disableWallet_{},*localPeerListener_{};
 QSpinBox *existingRpcPort_{}, *existingPeerPort_{};
 QLineEdit* existingPeers_{};
 QString setupError_,connectionIssue_;
 QJsonObject miningDetails_;
 std::function<void(bool)> apply_;
 bool configured_{},pending_{},setupBusy_{},walletDisabled_{},miningPresent_{},defaultMiningMain_{},haveList_{};
};
}
