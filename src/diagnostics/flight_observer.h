#pragma once

#include "diagnostics/flight_recorder.h"

namespace pgn::diagnostics {

// Turns the periodic status sample and the miner's own packets into events.
// The sample is the document of a manual recording, plus an optional "live"
// object: miner_message, network_issue, own_gateway, own_gateway_exit.
class FlightObserver {
public:
    explicit FlightObserver(FlightRecorder& recorder) : recorder_(recorder) {}

    void observe(const QJsonObject& sample, qint64 nowMs);
    // Process events and status packets of the mining program.
    void miner(const QString& event, const QJsonObject& detail, qint64 nowMs);
    void nodes(const QJsonArray& results);
    // minerListing(), read from time to time.
    void minerFolder(const QJsonObject& listing);

    bool idleWhileRequested() const;
    // What only a continuous observer knows, for the export.
    QJsonObject snapshot(qint64 nowMs) const;

private:
    struct Gpu {
        int low = 0, high = 0;
        bool idle = false, busy = false;
        qint64 since = 0;
    };

    void observeGpus(const QJsonObject& hardware, qint64 nowMs);
    void observeProgress(const QJsonObject& ticket, qint64 nowMs);
    void observeChain(const QJsonObject& network, const QString& issue, qint64 nowMs);

    FlightRecorder& recorder_;
    QHash<QString, Gpu> gpus_;
    QHash<QString, qint64> limitedAt_;  // when heat or its hardware last slowed a card
    bool requested_ = false;
    QString phase_;
    qint64 firstSeen_ = 0, requestedSince_ = 0, lastComputing_ = 0, lastPacket_ = 0, packets_ = 0;
    qint64 height_ = -1, heightSince_ = 0;
    bool chainStalled_ = false;
    QString progress_;
    qint64 progressSince_ = 0;
    bool progressStalled_ = false;
    double rate_ = 0;
    qint64 rateSince_ = 0, heartbeat_ = 0;
};

} // namespace pgn::diagnostics
