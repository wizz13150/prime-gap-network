#pragma once
#include <QWidget>
#include <QJsonObject>
#include <QJsonArray>
struct FrontierTelemetrySnapshot;
namespace pgn::ui {
QWidget* createMiningResultsView(const QString& productRoot,QWidget* parent=nullptr,bool testnet=true,
                                 bool ticketScopedTiming=false,const QString& legacyRootGenesis={});
void presentMiningRecordEligibility(QWidget*,const QJsonArray&);
void presentMiningResultsSource(QWidget*,const FrontierTelemetrySnapshot&);
void presentMiningTicketData(QWidget*,const QJsonObject&);
void presentMiningResultsIndex(QWidget*,const QJsonObject&);
void presentMiningProductivity(QWidget*,const QJsonArray&,const QString& ticketWidth);
void presentMiningNetworkMetrics(QWidget*,const QJsonObject&,const QString& expectedGenesis);
void presentMiningNetworkTicketCounts(QWidget*,qint64 total,qint64 confirmed);
void presentMiningNetworkGoldState(QWidget*,const QJsonObject& state);
void observeMiningNetworkTip(QWidget*,const QString& genesis,const QString& hash,qint64 height);
// Alex 19 Dec 2026: tab 01 lives without a GPU. Where the explorer keeps the rewards it read from the chain: a computer
// with no ticket of its own shows the network's best and latest gaps there.
void setMiningRewardsDirectory(QWidget*,const QString& directory);
}
