#pragma once
#include "ui/network_power.h"
#include "wallet/public_work_merge.h"
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QSaveFile>
#include <QSet>
#include <QThreadPool>
#include <QTimer>
#include <array>
#include <atomic>
#include <boost/multiprecision/cpp_int.hpp>
#include <functional>
#include <memory>

namespace pgn::ui {

// The starts of the ranges, gathered from the list of tickets the node already gives tab 02: nothing new is asked of the
// miners, the gateway or the Core. The list holds the tickets under way first, then the settled ones, the newest block
// first (getpgnworkview). Each reading goes down to the blocks known at the one before; older pages then come one by one
// until the longest period of the graph is covered. What was read is kept in a small file.
class NetworkPowerFeed final : public QObject {
public:
    using Reply = std::function<void(QJsonObject, QString)>;
    static constexpr int PageRows = 100;     // the most a node gives in one answer
    static constexpr int SharedRows = 10;    // read twice from one page to the next, so that a list that moves leaves no hole
    static constexpr int MostPages = 100;
    static constexpr qint64 KeptSeconds = 7 * 86400 + 2 * network_power::AverageSeconds; // the graph shows seven days
    static constexpr qint64 AgainSeconds = 60, WriteSeconds = 300;

    explicit NetworkPowerFeed(QString genesis, QString file, QObject* parent = nullptr)
        : QObject(parent), genesis_(std::move(genesis)), file_(std::move(file))
    {
        timer_.setInterval(5000);
        connect(&timer_, &QTimer::timeout, this, [this] { step(); });
    }

    // Asks one page of the list; false when no node can be asked now.
    std::function<bool(int offset, Reply done)> readPage;
    std::function<void()> changed;
    std::function<qint64()> clock = [] { return QDateTime::currentSecsSinceEpoch(); };

    void start()
    {
        // The kept file is read beside the interface.
        QThreadPool::globalInstance()->start([self = QPointer<NetworkPowerFeed>(this), app = QCoreApplication::instance(), path = file_] {
            QFile file(path);
            const auto kept = file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object() : QJsonObject{};
            QMetaObject::invokeMethod(app, [self, kept] {
                if (!self) return;
                self->restore(kept);
                self->timer_.start();
                self->step();
            }, Qt::QueuedConnection);
        });
    }

    // The first page, when tab 02 has just read it.
    void observe(const QJsonObject& page)
    {
        if (!sweep_.open) take(0, page);
    }

    void step()
    {
        const auto now = clock();
        if (asked_ > 0 && now >= asked_ && now - asked_ < AgainSeconds) return tellIfNew();
        if (sweep_.open) ask(sweep_.next);
        else if (!known_ || now < readAt_ || now - readAt_ >= AgainSeconds) ask(0);
        else if (olderWanted(now)) ask(int(std::max<qint64>(0, starts_.size() + deeper_ - SharedRows)), true);
        tellIfNew();
    }

    // The power at each of these times; nothing where the list was not read.
    std::vector<std::optional<double>> at(const std::vector<qint64>& times) const
    {
        std::vector<std::optional<double>> out(times.size());
        if (!known_) return out;
        // Several graphs ask for the same times, again and again: the same list gives the same answer.
        for (const auto& told : told_)
            if (told.revision == revision_ && told.times == times) return told.power;
        QVector<RangeStart> starts;
        starts.reserve(starts_.size());
        qint64 now = readAt_;
        for (const auto& start : starts_) {
            starts.append(start);
            now = std::max(now, start.issued);  // a clock behind the network
        }
        out = workingPower(starts, since_, now, times);
        for (std::size_t i = 0; i < times.size(); ++i)
            if (times[i] > now + network_power::LateSeconds) out[i].reset();
        told_[toldNext_++ % told_.size()] = {revision_, times, out};
        return out;
    }
    std::optional<double> now() const { return at({clock()}).front(); }
    quint64 revision() const { return revision_; }

    // Different miners who handed in a report since the first ticket; -1 while the list was not read to its end.
    qint64 minersSoFar() const { return whole_ ? miners_.size() : -1; }
    qint64 since() const { return since_; }
    bool known() const { return known_; }
    qsizetype size() const { return starts_.size(); }

    QJsonObject kept() const
    {
        QJsonArray starts;
        for (auto it = starts_.cbegin(); it != starts_.cend(); ++it)
            starts.append(QJsonArray{it.key(), it->miner, it->issued, it->positions, it->finished});
        return {{"schema", "PGN_NETWORK_POWER_V1"}, {"genesis", genesis_}, {"height", height_}, {"since", since_},
                {"read", readAt_}, {"whole", whole_}, {"miners", QJsonArray::fromStringList(QStringList(miners_.cbegin(), miners_.cend()))},
                {"starts", starts}};
    }
    void restore(const QJsonObject& kept)
    {
        if (known_ || kept.value("schema") != "PGN_NETWORK_POWER_V1" || kept.value("genesis") != genesis_) return;
        for (const auto& value : kept.value("starts").toArray()) {
            const auto row = value.toArray();
            if (row.size() == 5 && !row[0].toString().isEmpty())
                starts_.insert(row[0].toString(), {row[1].toString(), row[2].toInteger(), row[3].toDouble(), row[4].toBool()});
        }
        for (const auto& miner : kept.value("miners").toArray()) miners_.insert(miner.toString());
        whole_ = kept.value("whole").toBool();
        height_ = kept.value("height").toInteger();
        since_ = kept.value("since").toInteger();
        readAt_ = kept.value("read").toInteger();
        known_ = height_ > 0 && !starts_.isEmpty();
        ++revision_;
    }

private:
    struct Sweep { bool open{}; int next{}, pages{}; qint64 top{}, begun{}; QSet<QString> seen; };

    bool olderWanted(qint64 now) const { return known_ && since_ > now - KeptSeconds && olderPages_ < MostPages; }

    void tell()
    {
        toldRevision_ = revision_;
        toldMinute_ = clock() / 60;
        if (changed) changed();
    }
    // The list read, or the minute on the screen: nothing else changes the number.
    void tellIfNew()
    {
        if (toldRevision_ != revision_ || toldMinute_ != clock() / 60) tell();
    }

    void ask(int offset, bool older = false)
    {
        if (!readPage) return;
        asked_ = clock();
        const auto turn = ++turn_;
        const QPointer<NetworkPowerFeed> guard(this);
        if (!readPage(offset, [guard, offset, older, turn](QJsonObject page, QString error) {
                if (!guard || turn != guard->turn_) return;
                guard->asked_ = 0;
                if (!error.isEmpty()) return;
                if (older) guard->takeOlder(offset, page);
                else guard->take(offset, page);
            }))
            asked_ = 0;
    }

    struct Page { int rows{}; bool last{}; qint64 lowest{}, newest{}; };

    Page merge(int offset, const QJsonObject& page)
    {
        Page out;
        const auto leases = page.value("leases").toArray();
        out.rows = int(leases.size());
        out.last = page.contains("active_lease_count") && offset + out.rows >= page.value("active_lease_count").toInteger();
        for (const auto& value : leases) {
            const auto lease = value.toObject();
            const auto key = lease.value("request").toString().left(16);
            if (key.isEmpty()) continue;
            const bool settled = !wallet::PublicWorkSource::unsettled(lease);
            RangeStart start{lease.value("miner_script").toString(), lease.value("issued_time").toInteger(), length(lease, page),
                             settled || !lease.value("report_root").toString().isEmpty()};
            sweep_.seen.insert(key);
            if (start.finished && !start.miner.isEmpty()) miners_.insert(start.miner);
            if (settled) {
                const auto height = lease.value("settlement_height").toInteger();
                if (height > 0) {
                    out.lowest = out.lowest ? std::min(out.lowest, height) : height;
                    out.newest = std::max(out.newest, start.issued);
                }
            }
            const auto held = starts_.find(key);
            if (held == starts_.end()) {
                starts_.insert(key, start);
            } else {
                // The hour is signed once: another node may only not know it.
                if (start.issued <= 0) start.issued = held->issued;
                start.finished = start.finished || held->finished;
                *held = start;
            }
        }
        return out;
    }

    static double length(const QJsonObject& lease, const QJsonObject& page)
    {
        using Integer = boost::multiprecision::cpp_int;
        const auto start = lease.value("start").toString(), end = lease.value("end").toString();
        try {
            if (!start.isEmpty() && !end.isEmpty()) {
                const Integer positions = Integer(end.toStdString()) - Integer(start.toStdString());
                if (positions > 0) return positions.convert_to<double>();
            }
        } catch (const std::exception&) {
        }
        return page.value("ticket_width").toString().toDouble();
    }

    void take(int offset, const QJsonObject& page)
    {
        if (page.value("genesis") != genesis_ || page.value("leases").toArray().isEmpty()) return;
        ++revision_;
        const auto now = clock();
        if (offset == 0) sweep_ = {true, 0, 0, page.value("height").toInteger(), now, {}};
        else if (!sweep_.open) return;
        const auto read = merge(offset, page);
        ++sweep_.pages;
        height_ = std::min(height_, sweep_.top);  // the chain went back
        const bool first = !known_;
        if (read.last) {
            since_ = 0;
            whole_ = true;
        } else if (read.lowest > 0 && first) {
            since_ = read.newest;
        } else if (read.lowest > 0 && sweep_.pages >= MostPages && read.lowest > height_) {
            // Closed for longer than the list may be walked: what was known before no longer joins up.
            since_ = read.newest;
            whole_ = false;
            starts_.removeIf([this](const auto& item) { return !sweep_.seen.contains(item.key()); });
        } else if (!(read.lowest > 0 && read.lowest <= height_)) {
            if (sweep_.pages >= MostPages) sweep_ = {};  // nothing but tickets under way: started again later
            else sweep_.next = offset + PageRows - SharedRows;
            return;
        }
        // Every ticket under way was read: one that is no longer there was given up, and its range never searched.
        starts_.removeIf([this](const auto& item) {
            return !item->finished && !sweep_.seen.contains(item.key()) && item->issued < sweep_.begun - network_power::LateSeconds;
        });
        height_ = sweep_.top;
        readAt_ = now;
        known_ = true;
        sweep_ = {};
        // A day more than the graph shows, so that the oldest starts leave once in a while and not at every reading.
        const auto oldest = now - KeptSeconds - 86400;
        if (starts_.removeIf([oldest](const auto& item) { return item->issued > 0 && item->issued < oldest; }))
            since_ = std::max(since_, oldest + network_power::AverageSeconds);
        save(now);
        tell();
    }

    void takeOlder(int offset, const QJsonObject& page)
    {
        if (page.value("genesis") != genesis_) return;
        ++olderPages_;
        ++revision_;
        const auto before = starts_.size();
        const auto rows = page.value("leases").toArray();
        const bool joins = std::any_of(rows.cbegin(), rows.cend(), [this](const QJsonValue& row) {
            return starts_.contains(row.toObject().value("request").toString().left(16));
        });
        if (!joins && !rows.isEmpty()) {
            deeper_ -= PageRows - SharedRows;  // tickets left the list since: a little higher
            return;
        }
        const auto read = merge(offset, page);
        sweep_ = {};
        if (read.last) {
            since_ = 0;
            whole_ = true;
        } else if (read.newest > 0) {
            since_ = std::min(since_, read.newest);
        }
        if (starts_.size() == before) deeper_ += PageRows - SharedRows;
        if (!olderWanted(clock())) saved_ = 0;
        save(clock());
        tell();
    }

    void save(qint64 now)
    {
        if (file_.isEmpty() || (saved_ > 0 && now >= saved_ && now - saved_ < WriteSeconds) || writing_->exchange(true)) return;
        saved_ = now;
        QThreadPool::globalInstance()->start([path = file_, kept = kept(), writing = writing_] {
            QDir().mkpath(QFileInfo(path).path());
            QSaveFile file(path);
            if (file.open(QIODevice::WriteOnly)) {
                file.write(QJsonDocument(kept).toJson(QJsonDocument::Compact));
                file.commit();
            }
            writing->store(false);
        });
    }

    const QString genesis_, file_;
    QTimer timer_;
    QHash<QString, RangeStart> starts_;  // by request
    QSet<QString> miners_;
    Sweep sweep_;
    qint64 height_{}, since_{}, readAt_{}, asked_{}, saved_{}, deeper_{};
    quint64 turn_{}, revision_{1}, toldRevision_{};
    qint64 toldMinute_{-1};
    struct Told { quint64 revision{}; std::vector<qint64> times; std::vector<std::optional<double>> power; };
    mutable std::array<Told, 6> told_;
    mutable std::size_t toldNext_{};
    int olderPages_{};
    bool known_{}, whole_{};
    std::shared_ptr<std::atomic_bool> writing_ = std::make_shared<std::atomic_bool>(false);
};

}  // namespace pgn::ui
