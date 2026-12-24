#pragma once
#include "wallet/wallet_manager.h"
#include "wallet/setup_selection.h"
#include <QWidget>
#include <functional>
class QBoxLayout;class QGroupBox;class QLabel;class QTableWidget;class QPushButton;class QToolButton;class QLineEdit;class QCheckBox;class QSpinBox;
namespace pgn::ui {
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
 std::function<QString()> chooseBackup;                         // the file to restore; replaced in the tests
 std::function<QString(const QString& suggested)> nameRestored; // empty: the user gave up
 void setMiningWalletPresent(bool);
 std::function<void()> onChainBootstrap;
protected:
 void resizeEvent(QResizeEvent*) override;
private:
 void updateSetupActions();
 QString chosenWallet()const;
 void updateWalletActions();
 QBoxLayout* maintenance_{};
 QGroupBox *bootstrapGroup_{},*walletGroup_{};
 pgn::wallet::WalletManager* manager_{};QLabel *location_{},*service_{},*message_{};
 QPushButton* bootstrap_{};QLabel* bootstrapStatus_{};
 QTableWidget* wallets_{};QPushButton* backup_{};QLabel* mining_{};QToolButton* more_{};QWidget* options_{};QPushButton *configure_{},*cancelChange_{},*reload_{},*create_{},*load_{},*select_{},*close_{};QToolButton* open_{};
 QWidget *setupFields_{},*walletControls_{};QLineEdit *directory_{},*setupWallet_{};QPushButton *applySetup_{},*existingSetup_{};
 QCheckBox *preserveNetwork_{},*disableWallet_{},*localPeerListener_{};
 QSpinBox *existingRpcPort_{}, *existingPeerPort_{};
 QLineEdit* existingPeers_{};
 QString setupError_;
 std::function<void(bool)> apply_;
 bool configured_{},pending_{},setupBusy_{},walletDisabled_{};
};
}
