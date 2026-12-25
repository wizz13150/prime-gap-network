#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>

#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>

namespace pgn::diagnostics {

struct FlightOptions {
    QString directory;
    qint64 segmentBytes = 512 * 1024;
    qint64 totalBytes = 5 * 1024 * 1024;
    qint64 keepMs = 48LL * 3600 * 1000;
    // The recorder never takes the last of the user's disk.
    qint64 reserveBytes = 64LL * 1024 * 1024;
    int writeDelayMs = 2000;
    int retryMs = 30000;
    // Per kind of event and minute; anything above is counted, not written.
    int eventsPerMinute = 60;
    std::function<qint64()> now;                      // Milliseconds since the epoch.
    std::function<qint64(const QString&)> freeBytes;  // Negative when unknown.
};

struct FlightHistory {
    QJsonArray events;
    int unreadableLines = 0;
    qint64 bytesOnDisk = 0;
    bool truncated = false;
};

// Always-on history of state changes. record() only queues: redaction and disk
// access stay on the recorder's own thread, so the interface never waits.
class FlightRecorder {
public:
    explicit FlightRecorder(FlightOptions options);
    ~FlightRecorder();
    FlightRecorder(const FlightRecorder&) = delete;
    FlightRecorder& operator=(const FlightRecorder&) = delete;

    void record(const QString& kind, const QJsonObject& detail = {});
    // Records only when the state of this channel differs from its last one.
    // The kind names the event when several channels share one (one per device).
    bool transition(const QString& channel, const QJsonObject& state, const QString& kind = {});
    void flush(int timeoutMs = 3000);

    // Oldest first. Waits for queued events, then reads the files.
    FlightHistory history(qint64 maximumBytes = 6 * 1024 * 1024);
    QJsonObject status() const;

private:
    struct Line {
        qint64 at;
        QByteArray bytes;
    };
    struct Budget {
        qint64 minute = 0;
        int used = 0;
        int suppressed = 0;
    };
    struct Event {
        qint64 at;
        qint64 number;
        QString kind;
        QJsonObject detail;
    };

    void run();
    void describePreviousSession();
    bool write(const QByteArray& lines);
    void prune();
    QStringList segments() const;

    FlightOptions options_;
    QString session_;
    mutable std::mutex mutex_;
    std::condition_variable wake_, written_;
    std::deque<Event> queue_;
    QHash<QString, QByteArray> channels_;
    QHash<QString, qint64> since_;
    QHash<QString, Budget> budgets_;
    qint64 number_ = 0, dropped_ = 0, requested_ = 0, completed_ = 0;
    qint64 writeFailures_ = 0;
    QString lastError_;
    bool stopping_ = false;
    // Encoded events that could not reach the disk yet; recorder thread only.
    std::deque<Line> unwritten_;
    std::thread thread_;
};

// One recorder per application; a no-op before it exists and after it is gone.
void installRecorder(FlightRecorder* recorder);
void recordEvent(const QString& kind, const QJsonObject& detail = {});
// How many events this session noted, -1 without a recorder.
qint64 recordedEvents();
void recordTransition(const QString& channel, const QJsonObject& state);
// Leaves a small marker when Horizon itself crashes, reported at the next start.
void installCrashMarker(const QString& file);

} // namespace pgn::diagnostics
