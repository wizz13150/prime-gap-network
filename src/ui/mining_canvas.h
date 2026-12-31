#pragma once
#include <QWidget>
#include <QVariant>
#include <QJsonObject>
#include <QJsonArray>
#include <QColor>
#include <functional>
#include <optional>
#include "wallet/chain_observation.h"
#include "verification/journal_reader.h"

struct FrontierTelemetrySnapshot;
struct FrontierResourceTelemetrySnapshot;
struct FrontierGapEvent;
namespace pgn::booking {class BookingModel;}

namespace pgn::ui {
QRectF miningToggleRect(QWidget*,const QString&); // its round Start or Stop button
QRectF miningExpandRect(QWidget*,const QString&);
bool miningExpanded(QWidget*,const QString&);
QRectF miningBudgetRect(QWidget*,const QString&);
void scrollMiningDevicesEnd(QWidget*);
QWidget* createMiningCanvas(QWidget* parent = nullptr);
// Native Mining uses compact device controls; scientific plots live in Number Lens.
void configureMiningDashboard(QWidget*);
// A viewport may shrink without forcing the fixed-band scientific dashboard
// to overlap its instruments or reduce its text below readable sizes.
// Scientific workspace reuses the exact indexed graph painter/controls, with
// no device cards, controller binding or secondary animation clock.
QWidget* createNumberLensCanvas(QWidget* parent = nullptr);
void bindObservationCatalog(QWidget*,const QString& database);
void bindNativeCatalog(QWidget*,const QString& database);
bool selectNativeGraphAxis(QWidget*,const QString& axis);
void presentNativeIndex(QWidget*,const QJsonObject&);
QJsonObject catalogDiagnostics(QWidget*);
void bindBookingModel(QWidget*,pgn::booking::BookingModel*);
QRectF reservationSegmentRect(QWidget*,const QString& id);
QColor miningDeviceAccent(QWidget*,const QString& device);
void presentDevice(QWidget*, const FrontierTelemetrySnapshot&, bool secondary = false);
// Isolated control observations never replace the production source or graph.
void presentTestDevice(QWidget*,const FrontierTelemetrySnapshot&);
// Voie B (lot 144): the lane of another card of this computer, mining with its own worker; never the primary lane.
void presentAdditionalDevice(QWidget*,const FrontierTelemetrySnapshot&);
// Another computer of this person: all its cards at once (an empty list takes them away). Orders are only asked for, never made here.
void presentRemoteCards(QWidget*,const QString& computer,const QString& name,qint64 ageMs,const QJsonArray& cards);
bool remoteMiningCard(QWidget*,const QString& computer,const QString& id);  // shown here as a card of that computer
QJsonArray miningCardsOfThisComputer(QWidget*);
QJsonArray commandedCards(QWidget*);  // the fresh cards of linked computers that this one may start: id, name, computer, computer_name, mining
QJsonObject miningCardMeasures(QWidget*);  // speed, watts and temperature by card, those of linked computers included; no old value
// An order of another computer of this person: start or stop at once, through the doors of the clicks made here.
void obeyMiningOrder(QWidget*,const QString& card,bool start,const QString& by,std::function<void(bool done,const QString& reason)>);
// Said of every start and stop asked of a card of this computer, by a click or by an order, before it is carried out.
void bindCardOrders(QWidget*,std::function<void(const QString& card,bool on)>);
// The card Recovery works on, or empties to work on; empty: none. Its band says Stop, `ending` once that was asked.
void presentRecoveryCard(QWidget*,const QString& card,bool ending);
// The same, for an order that reaches the miner without this view.
void tellCardOrder(QWidget*,const QString& card,bool on);
bool obeyingRemoteOrder(QWidget*);  // while its door is being opened: such an order moves no other card and opens no window
void bindRemoteMiningControls(QWidget*,std::function<void(const QString& computer,const QString& card,const QString& request,bool on)>);
// Several cards mining (voie B): the selected card (empty = none, every card drawn as before) and its click.
void selectMiningCard(QWidget*,const QString& id);
void bindMiningCardSelection(QWidget*,std::function<void(const QString&)>);
void presentCpuInventory(QWidget*, const QJsonObject&);
void presentCpuController(QWidget*, const QJsonObject& inventory, const QJsonObject& status, bool connected=true);
void presentResources(QWidget*, const FrontierResourceTelemetrySnapshot&);
// RR: display-only live values for a card the 5 s inventory already presented (no history point).
bool presentLiveResourceValues(QWidget*, const QString& deviceId, std::optional<double> utilizationPercent,
    std::optional<double> powerWatts, std::optional<double> temperatureC, std::optional<double> smClockMhz,
    std::optional<double> memoryClockMhz);
// RR test hook: the utilization a presented card currently shows.
std::optional<double> liveResourceUtilization(QWidget*, const QString& deviceId);
void presentNetwork(QWidget*,const std::optional<pgn::wallet::ChainObservation>&);
void presentVerificationReceipt(QWidget*,const pgn::verification::LatestReceipt&);
void presentLocalSourceProofStatus(QWidget*,const QJsonObject&);
void presentGap(QWidget*, const FrontierGapEvent&, bool secondary = false);
void bindMiningControls(QWidget*, std::function<void(const QString&, const QString&, bool)>);
void bindMiningResourceControls(QWidget*, std::function<void(const QString&, const QString&, bool, int)>);
// What this computer was asked for a card, read when an order comes: the card itself is drawn a moment later.
enum class MinerIntent { Off, On, WaitsToStart };
void bindMinerIntent(QWidget*, std::function<MinerIntent(const QString&)>);
void resolveDeviceControl(QWidget*, const QString& deviceId, const QString& requestId,
                          bool applied, const QString& detail);
QVariantList miningCardStates(QWidget*);
// The graphics cards this person manages, in the order of tab 01: those of this computer, then those of the linked ones.
struct ManagedCard {QString id,name;bool on{},late{};};
QVector<ManagedCard> managedCards(QWidget*);
QJsonArray miningDeviceRates(QWidget*);
QStringList miningTooltips(QWidget*);
void beginHistoryBatch(QWidget*);
void endHistoryBatch(QWidget*);
}
