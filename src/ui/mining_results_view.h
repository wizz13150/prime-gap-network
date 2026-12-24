#pragma once
#include <QWidget>
#include <QJsonObject>
#include <QJsonArray>
#include <optional>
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
void presentMiningNetworkPower(QWidget*,std::optional<double> power,qint64 minersSoFar);
void observeMiningNetworkTip(QWidget*,const QString& genesis,const QString& hash,qint64 height);
}
