#pragma once
#include <QString>
#include <QJsonObject>
#include <QJsonArray>
#include <QMap>
#include "wallet/chain_observation.h"
#include <functional>
class QWidget;
namespace pgn::social {enum class NameLinkSide;}
namespace pgn::wallet {class CoreRuntime;}
namespace pgn::ui {
// The local Core behind a wallet view, or nullptr (Number Lens reads its blocks).
pgn::wallet::CoreRuntime* walletNetworkRuntime(QWidget*);
class NetworkMetricsHub;
using WalletAccountRequest=std::function<void(const QString&,const QJsonArray&,std::function<void(QJsonValue,QString)>)>;
using WalletObservationSink=std::function<void(const std::optional<pgn::wallet::ChainObservation>&)>;
QWidget* createWalletCoreView(const QString& productRoot, WalletObservationSink observe={}, bool testnet=false,
                              WalletAccountRequest protectedWallet={}, bool hasProtectedWallet=false);
QWidget* createLightWalletAccountView(WalletAccountRequest,NetworkMetricsHub*,bool testnet);
bool showProtectedWalletReceive(QWidget*);
void bindWalletStartupAttention(QWidget*,std::function<void(QString)>);
void bindWalletUpdates(QWidget*,std::function<void()>);
void bindWalletPeerNetworkPlaces(QWidget*,std::function<QString()>);
void readWalletLocalConnection(QWidget*,std::function<void(QJsonObject,QString)>);
QJsonArray walletCoreRpcDiagnosticHistory(QWidget*);
// Diagnostic study of 9 Dec 2026, step 7a: the state of the wallets in counts and yes/no only, never a wallet
// name, a path or an amount. Empty when the view has no wallet manager.
QJsonObject walletCoreDiagnosticWallets(QWidget*);
QMap<QString,QString> walletStorageDirectories(QWidget*);
void stopWalletCoreForUpdate(QWidget*,std::function<void(QString)>);
// `waiting`: told once, in words for the user, when the node takes more than a few seconds to leave.
// `forUpdate`: the updater waits 75 s and no more. A node that is still leaving then is started again once it is gone.
void stopWalletCoreForClose(QWidget*,std::function<void(QString)>,std::function<void(QString)> waiting={},bool forUpdate=false);
// Clean stop of the owned Core, then the same verified start as Horizon's own. An empty text = started again.
void restartWalletCore(QWidget*,std::function<void(QString)>);
void readWalletTicketPage(QWidget*,int,std::function<void(QJsonObject,QString)>);
void readWalletPublicTicketView(QWidget*,int,std::function<void(QJsonObject,QString)>);
void readWalletTicketDetails(QWidget*,const QString&,std::function<void(QJsonObject,QString)>);
void readWalletTicketNumber(QWidget*,const QString&,std::function<void(QJsonObject,QString)>,std::function<void(QJsonObject)>);
void readWalletTicketAtlas(QWidget*,const QString&,const QString&,int,std::function<void(QJsonObject,QString)>);
void readWalletAuditActivity(QWidget*,qint64,const QString&,const QJsonArray&,std::function<void(QJsonObject,QString)>);
void readWalletAuditVerdicts(QWidget*,const QJsonArray&,std::function<void(QJsonObject,QString)>);
void readWalletLegacyCycleAudits(QWidget*,const QJsonObject&,std::function<void(QJsonObject,QString)>);
void readWalletAuditDetails(QWidget*,const QString&,std::function<void(QJsonObject,QString)>);
void readWalletSigningIdentity(QWidget*,const QString&,std::function<void(QJsonValue,QString)>);
void requestWalletAudit(QWidget*,const QString&,const QJsonArray&,std::function<void(QJsonValue,QString)>);
void signWalletAudit(QWidget*,const QString&,const QString&,std::function<void(QJsonValue,QString)>);
QString walletSocialBinding(QWidget*);
void readWalletSocialContext(QWidget*,const QString&,std::function<void(QJsonObject,QString)>);
// The node's own public-name address (label "Horizon Public Name"), for a node that does not mine.
void readWalletPublicNameIdentity(QWidget*,std::function<void(QJsonObject,QString)>);
void requestWalletDisplayLink(QWidget*,const QString&,const QJsonArray&,std::function<void(QJsonValue,QString)>);
void signWalletDisplayLink(QWidget*,const QString&,const QString&,pgn::social::NameLinkSide,const QString&,const QByteArray&,std::function<void(QString,QString)>);
void signWalletSocialAccess(QWidget*,const QString&,const QString&,const QString&,const QString&,const QByteArray&,std::function<void(QString,QString)>);
void requestWalletSocial(QWidget*,const QString&,const QJsonArray&,std::function<void(QJsonValue,QString)>);
void signWalletSocial(QWidget*,const QString&,const QString&,const QString&,const QByteArray&,std::function<void(QJsonValue,QString)>);
void verifyWalletSocial(QWidget*,const QString&,const QString&,const QByteArray&,const QString&,std::function<void(bool,QString)>);
void inspectWalletBlock(QWidget*,const QString&);
void showWalletNetworkChart(QWidget* wallet);
void openWalletAuditExplorer(QWidget* wallet,QWidget* owner);
void openAuditExplorerDialog(QWidget* owner,const std::function<QWidget*(QWidget*)>& createView);
std::optional<pgn::wallet::GoldBlockReading> walletGoldBlockReading(const QWidget*,const pgn::wallet::ChainObservation&,const QDateTime&);
void bindWalletNetworkMetrics(QWidget*,QWidget* owner,std::function<void(const QJsonObject&,const QString&)>);
void observeWalletGatewaySearch(QWidget*,const QString& tip,const QJsonObject&);
// The graph of this wallet, null for another widget.
class NetworkMetricsHub;
NetworkMetricsHub* walletNetworkMetrics(QWidget*);
}
