#pragma once

#include "ui/home_state.h"
#include "social/social_chain_gold.h"
#include "wallet/exact_rpc_money.h"

#include <QDynamicPropertyChangeEvent>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QObject>
#include <QSet>
#include <QTimer>
#include <QTimeZone>
#include <QVariant>
#include <QtConcurrentRun>
#include <array>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <utility>

namespace pgn::app {

// Horizon's existing readers own the data and its lifetime. This feed adds
// no polling or I/O. It coalesces their publications for the visible consumers.
class HomeFeed final : public QObject {
public:
    struct Reading {
        ui::HomeState state;
        std::vector<ui::HomeEvent> events;
    };

    explicit HomeFeed(QObject* owner = nullptr) : QObject(owner)
    {
        publish_.setSingleShot(true);
        connect(&publish_, &QTimer::timeout, this, [this] { if (present) present(); });
    }
    ~HomeFeed() override { if (ticketCancel_) ticketCancel_->store(true); }

    std::function<void()> present;

    void watch(QObject* source, QList<QByteArray> properties, std::function<void()> read)
    {
        if (!watchers_.contains(source)) {
            source->installEventFilter(this);
            connect(source, &QObject::destroyed, this, [this, source] { watchers_.remove(source); });
        }
        auto& watched = watchers_[source];
        for (const auto& property : properties) watched.insert(property, read);
    }

    void show(bool home, bool summary)
    {
        homeVisible_ = home;
        summaryVisible_ = summary;
        if (!home) {
            events_.clear();
            if (ticketCancel_) ticketCancel_->store(true);
        }
        if (!home && !summary) {
            publish_.stop();
            return;
        }
        publish_.start(0);
    }

    void schedule()
    {
        if ((homeVisible_ || summaryVisible_) && !publish_.isActive()) publish_.start(0);
    }

    void setPeriod(ui::HomePeriod period)
    {
        period_ = period;
        schedule();
    }

    void setNotice(std::optional<ui::HomeNotice> notice)
    {
        if (notice && (notice->text.trimmed().isEmpty() || !notice->time.isValid())) notice.reset();
        if (notice)
            fact(ui::HomeKind::Announcement, notice->time.toString(Qt::ISODateWithMs) + u'/' + notice->text,
                notice->time <= started_);
        state_.notice = std::move(notice);
        schedule();
    }

    void head(const QString& hash, qint64 height, const QDateTime& observed, const QDateTime& time,
              std::optional<quint64> peers, QString sync)
    {
        const auto label = words(std::move(sync));
        if ((hash.isEmpty() || (tip_ == hash && (!time.isValid() || state_.node.blockTime == time))) &&
            (!observed.isValid() || observed <= state_.readAt) && state_.node.peers == peers && state_.node.sync == label)
            return;
        if (!hash.isEmpty() && height >= 0) {
            if (tip_ != hash) {
                if (!initialHeight_) initialHeight_ = quint64(height);
                fact(ui::HomeKind::Block, hash, tip_.isEmpty() || height <= height_);
                tip_ = hash;
                height_ = height;
                state_.node.height = quint64(height);
                state_.node.blockTime = time;
            } else if (time.isValid()) {
                state_.node.blockTime = time;
            }
        }
        if (observed.isValid()) state_.readAt = std::max(state_.readAt, observed);
        state_.node.peers = peers;
        state_.node.sync = label;
        schedule();
    }

    void networkIndex(const QJsonObject& index)
    {
        state_.node.lightServed.reset();
        if (index.value("reason") != "stale")
            for (const auto& item : index.value("nodes").toArray()) {
                const auto row = item.toObject();
                if (row.value("own") != true) continue;
                state_.node.lightServed = count(row.value("places").toObject().value("light").toArray().at(0));
                break;
            }
        schedule();
    }

    void chain(QString name) { state_.node.chain = words(std::move(name)); }
    void updateStatus(QString status) { state_.node.updates = words(std::move(status)); schedule(); }

    void metrics(const QJsonObject& sample)
    {
        const auto tip = sample.value("bestblockhash").toString();
        const auto points = sample.value("points").toArray();
        const auto point = points.isEmpty() ? QJsonObject{} : points.last().toObject();
        const auto target = point.value("merit_target_q16").toInteger(-1);
        if (tip.isEmpty() || point.value("hash").toString() != tip || target <= 0) return;
        if (difficultyTip_ == tip && difficulty_ == double(target) / 65536.) return;
        difficultyTip_ = tip;
        difficulty_ = double(target) / 65536.;
        schedule();
    }

    void mining(const QJsonObject& frame, const QVariant& desired, const QJsonObject& hardware,
                const QVariant& progress, const QVariant& eta, const QJsonObject& best)
    {
        ui::HomeMining value;
        const auto phase = frame.value("phase").toString();
        if (desired.isValid()) {
            if (!desired.toBool()) value.active = false;
            else if (!phase.isEmpty())
                value.active = frame.value("source_stale") != true &&
                    (phase.compare(QStringLiteral("Searching"), Qt::CaseInsensitive) == 0 ||
                     phase.compare(QStringLiteral("Computing"), Qt::CaseInsensitive) == 0 ||
                     phase.compare(QStringLiteral("Auditing"), Qt::CaseInsensitive) == 0);
        }
        const auto devices = hardware.value("devices").toArray();
        if (devices.size() == 1) value.device = words(devices.first().toObject().value("name").toString());
        const auto number = frame.value("ticket_number");
        value.ticket = words(number.isString() ? number.toString() :
            count(number) ? QString::number(*count(number)) : QString{});
        value.stage = words(phase);
        bool ok = false;
        const auto fraction = progress.toDouble(&ok);
        if (ok && fraction >= 0 && fraction <= 1) value.progress = fraction;
        const auto seconds = eta.toLongLong(&ok);
        if (ok && seconds >= 0) value.etaSeconds = quint64(seconds);
        if (!frame.value("ticket_id").toString().isEmpty() && best.value("ticket_id") == frame.value("ticket_id")) {
            for (const auto& row : best.value("rows").toArray())
                if (const auto gap = count(row.toObject().value("gap")); gap && (!value.bestGap || *gap > *value.bestGap))
                    value.bestGap = gap;
        }
        miningRequest_ = frame.value("request_id").toString();
        state_.mining = std::move(value);
    }

    void deliveries(const QJsonArray& rows)
    {
        for (const auto& item : rows) {
            const auto row = item.toObject();
            const auto id = row.value("request_id").toString();
            if (id.isEmpty()) continue;
            if (row.value("confirmed") == true) fact(ui::HomeKind::VerifiedWork, id, !deliveryBaseline_);
        }
        deliveryBaseline_ = true;
        schedule();
    }

    void auditActivity(const QJsonObject& view)
    {
        const auto height = view.value("state").toObject().value("height").toInteger(-1);
        if (height < 0) return;
        auditRows_ = view.value("audits").toArray();
        const auto previous = auditHeight_;
        for (const auto& item : auditRows_) {
            const auto audit = item.toObject();
            const auto request = audit.value("request_id").toString();
            if (request.isEmpty()) continue;
            for (const auto& row : audit.value("jobs").toArray()) {
                const auto job = row.toObject();
                const auto passed = job.value("passed_height").toInteger(-1);
                const auto slot = job.value("slot").toInteger(-1);
                const auto attempt = job.value("attempt").toInteger(-1);
                if (job.value("state") != "passed" || passed < 0 || passed > height || slot < 0 || attempt < 0) continue;
                fact(ui::HomeKind::Audit, QStringLiteral("%1/%2/%3").arg(request).arg(slot).arg(attempt),
                    previous < 0 || passed <= previous);
            }
        }
        auditHeight_ = std::max(auditHeight_, height);
        schedule();
    }

    void golds(const QVector<social::ChainGold>& golds, const QDateTime& observed)
    {
        if (golds.isEmpty()) {
            if (news_) news_.reset();
            schedule();
            return;
        }
        auto facts = std::make_shared<std::vector<ui::HomeFact>>();
        facts->reserve(size_t(golds.size()));
        for (const auto& gold : golds) {
            if (gold.block.isEmpty() || gold.time <= 0 || gold.height <= 0) continue;
            ui::HomeFact item;
            item.kind = ui::HomeKind::Gold;
            item.id = gold.block;
            item.time = QDateTime::fromSecsSinceEpoch(gold.time, QTimeZone::UTC);
            item.actor = words(gold.owner);
            item.block = quint64(gold.height);
            if (gold.gap >= 0) item.gap = quint64(gold.gap);
            if (std::isfinite(gold.merit) && gold.merit >= 0) item.merit = gold.merit;
            if (gold.judged) {
                item.firstGold = gold.first;
                item.meritRecord = item.merit && *item.merit >= social::MeritRecordFloor && gold.best >= 0 && *item.merit > gold.best;
            }
            facts->push_back(std::move(item));
        }
        std::stable_sort(facts->begin(), facts->end(), [](const auto& a, const auto& b) { return a.time > b.time; });
        if (news_ && sameFacts(*news_, *facts)) return;
        const auto previous = goldHeight_;
        for (const auto& item : *facts) {
            if (!item.block) continue;
            fact(ui::HomeKind::Gold, item.id, !previous || *item.block <= *previous ||
                (initialHeight_ && *item.block <= *initialHeight_));
            goldHeight_ = std::max(goldHeight_, item.block);
        }
        news_ = std::move(facts);
        state_.readAt = std::max(state_.readAt, observed);
        schedule();
    }

    void wallet(const QJsonObject& sums, const QJsonArray& rows, bool historyKnown, QString unit, bool hidden, bool reset,
                const QDateTime& observed)
    {
        if (reset) {
            walletBaseline_ = {};
            walletKnown_ = false;
            state_.wallet = {};
        }
        hiddenWallet_ = hidden;
        if (observed.isValid()) state_.readAt = std::max(state_.readAt, observed);
        state_.wallet.unit = words(std::move(unit));
        state_.wallet.balance = pgn::wallet::exactAtomicField(sums, "trusted");
        state_.wallet.immature = pgn::wallet::exactAtomicField(sums, "immature");
        if (historyKnown && (!state_.wallet.payments || walletRaw_ != rows)) {
            walletRaw_ = rows;
            auto payments = std::make_shared<std::vector<ui::HomeFact>>();
            QSet<QString> transactionIds;
            for (const auto& raw : rows) {
                const auto row = raw.toObject();
                const auto category = row.value("category").toString();
                const auto id = row.value("txid").toString();
                const auto seconds = row.value("blocktime").toInteger(row.value("time").toInteger(-1));
                if ((category != "receive" && category != "send" && category != "generate") ||
                    row.value("confirmations").toInteger() <= 0 || seconds <= 0 || id.isEmpty()) continue;
                ui::HomeFact item;
                item.kind = ui::HomeKind::Payment;
                item.id = id;
                item.time = QDateTime::fromSecsSinceEpoch(seconds, QTimeZone::UTC);
                item.amount = pgn::wallet::exactAtomicField(row, "amount");
                if (transactionIds.contains(id)) {
                    // This is a transaction list. An amount of one output does
                    // not describe a transaction with multiple wallet entries.
                    for (auto& payment : *payments)
                        if (payment.id == id) { payment.amount.reset(); break; }
                    continue;
                }
                transactionIds.insert(id);
                payments->push_back(std::move(item));
            }
            std::stable_sort(payments->begin(), payments->end(), [](const auto& a, const auto& b) { return a.time > b.time; });
            const auto previous = walletBaseline_;
            for (const auto& item : *payments) {
                fact(ui::HomeKind::Payment, item.id, !walletKnown_ || hidden || item.time < previous);
                walletBaseline_ = std::max(walletBaseline_, item.time);
            }
            walletKnown_ = true;
            if (!state_.wallet.payments || !sameFacts(*state_.wallet.payments, *payments))
                state_.wallet.payments = std::move(payments);
        } else if (!historyKnown) state_.wallet.payments.reset();
        if (hidden) std::erase_if(events_, [](const auto& event) { return event.kind == ui::HomeKind::Payment; });
        schedule();
    }

    template<class Account>
    void account(const Account& account, bool reset)
    {
        const auto& history = account.displayedHistory();
        const bool changed = reset || lastAccountHistory_.lock() != history;
        lastAccountHistory_ = history;
        const bool hidden = account.amountsHidden();
        if (reset) walletRows_ = {};
        if (changed && history) {
            walletRows_ = {};
            // Same newest-first list as Account. Bound the Home panel to the
            // recent entries rather than walking the whole wallet history.
            const auto limit = std::min(history->rows.size(), size_t(Account::HistoryRows));
            for (size_t i = 0; i < limit; ++i) walletRows_.append(history->rows[i].entry);
        }
        wallet(account.displayedSums().value_or(QJsonObject{}), walletRows_, bool(history),
            account.unit(), hidden, reset, QDateTime::currentDateTimeUtc());
    }

    void allTimeMiners(qint64 count)
    {
        miners_ = count < 0 ? std::nullopt : std::optional<quint64>(quint64(count));
        schedule();
    }

    template<class Ranking>
    void dailyMiners(const Ranking& snapshot)
    {
        if (!snapshot.authenticated || !snapshot.leaderboardPeriod || !snapshot.leaderboardPeriod->utcStart) return;
        const auto& period = *snapshot.leaderboardPeriod;
        const auto day = QDateTime::fromSecsSinceEpoch(*period.utcStart, QTimeZone::UTC);
        if (!day.isValid() || day.time() != QTime(0, 0) || period.total < 0) return;
        if (auto previous = dailyMiners_.find(day.date()); previous != dailyMiners_.end() && previous->height > period.height)
            return;
        dailyMiners_.insert(day.date(), {period.height, quint64(period.total)});
        while (dailyMiners_.size() > 2) dailyMiners_.erase(dailyMiners_.begin());
        schedule();
    }

    void allTimeRanges(qint64 confirmed)
    {
        allRanges_ = confirmed < 0 ? std::nullopt : std::optional<quint64>(quint64(confirmed));
        schedule();
    }

    // The existing reader publishes one complete chain, with Unix timestamps
    // and settled counts. Aggregate once at source publication, away from GUI.
    struct TicketHistory {
        ui::HomeSeries series;
        QHash<QDate, quint64> days;
        QHash<QDate, ui::HomeSeries> daySeries;
        quint64 total{};
    };

    static TicketHistory ticketHistory(const QJsonArray& rows, const std::atomic_bool* cancel = nullptr)
    {
        TicketHistory result;
        auto series = std::make_shared<std::vector<ui::HomePoint>>();
        QMap<qint64, quint64> hours;
        for (const auto& item : rows) {
            if (cancel && cancel->load(std::memory_order_relaxed)) return {};
            const auto row = item.toArray();
            const auto time = row.at(0).toInteger(-1);
            const auto settled = count(row.at(1));
            if (time <= 0 || !settled) return {};
            const auto day = QDateTime::fromSecsSinceEpoch(time, QTimeZone::UTC).date();
            result.days[day] += *settled;
            result.total += *settled;
            hours[(time / 3600) * 3600] += *settled;
        }
        series->reserve(size_t(hours.size()));
        QDate currentDay;
        std::shared_ptr<std::vector<ui::HomePoint>> currentSeries;
        for (auto it = hours.cbegin(); it != hours.cend(); ++it) {
            if (cancel && cancel->load(std::memory_order_relaxed)) return {};
            const auto time = QDateTime::fromSecsSinceEpoch(it.key(), QTimeZone::UTC);
            if (time.date() != currentDay) {
                currentDay = time.date();
                currentSeries = std::make_shared<std::vector<ui::HomePoint>>();
                result.daySeries.insert(currentDay, currentSeries);
            }
            const ui::HomePoint point{time, double(it.value())};
            currentSeries->push_back(point);
            series->push_back(point);
        }
        result.series = std::move(series);
        return result;
    }

    void tickets(QString tip, TicketHistory history)
    {
        ticketsTip_ = std::move(tip);
        tickets_ = std::move(history);
        schedule();
    }

    void receiveTickets(const QString& tip, const QJsonArray& rows)
    {
        if (tip != ticketSourceTip_ && ticketCancel_) ticketCancel_->store(true);
        ticketSourceTip_ = tip;
        ticketSourceRows_ = rows;
        schedule();
    }

    void prepareTickets()
    {
        if (!homeVisible_ || ticketWork_ || ticketSourceTip_ != tip_ ||
            ticketSourceTip_ == ticketsTip_ || ticketSourceRows_.isEmpty()) return;
        ticketWork_ = true;
        ticketCancel_ = std::make_shared<std::atomic_bool>(false);
        auto* watcher = new QFutureWatcher<TicketHistory>(this);
        connect(watcher, &QFutureWatcher<TicketHistory>::finished, this, [this, watcher, tip = ticketSourceTip_, cancel = ticketCancel_] {
            ticketWork_ = false;
            ticketCancel_.reset();
            if (!cancel->load() && tip == ticketSourceTip_) tickets(tip, watcher->result());
            else schedule();
            watcher->deleteLater();
        });
        watcher->setFuture(QtConcurrent::run([rows = ticketSourceRows_, cancel = ticketCancel_] {
            return ticketHistory(rows, cancel.get());
        }));
    }

    Reading take(const QDateTime& now)
    {
        prepareTickets();
        auto result = state_;
        addAuditSlots(result.mining);
        result.period = period_;
        const auto day = now.toUTC().date().addDays(period_ == ui::HomePeriod::Yesterday ? -1 : 0);
        if (period_ != ui::HomePeriod::AllTime) result.periodDay = day;
        if (!tip_.isEmpty() && difficultyTip_ == tip_) result.node.difficulty = difficulty_;
        if (result.node.blockTime.isValid() && result.node.blockTime <= now)
            result.node.blockAgeSeconds = quint64(result.node.blockTime.secsTo(now));
        result.chainNews = news_;
        if (hiddenWallet_) {
            result.wallet.amountsHidden = true;
            result.wallet.balance.reset();
            result.wallet.immature.reset();
            result.wallet.payments.reset();
        }
        if (period_ == ui::HomePeriod::AllTime) {
            result.totals.miners = miners_;
            result.totals.ranges = allRanges_;
        } else if (const auto daily = dailyMiners_.constFind(day); daily != dailyMiners_.cend()) {
            result.totals.miners = daily->miners;
        }
        if (!tip_.isEmpty() && ticketsTip_ == tip_ && tickets_.series) {
            if (period_ == ui::HomePeriod::AllTime) {
                result.settledTickets = tickets_.series;
                result.totals.ranges = tickets_.total;
            }
            else {
                result.settledTickets = tickets_.daySeries.value(day);
                if (result.settledTickets) result.totals.ranges = tickets_.days.value(day);
            }
        }
        return {std::move(result), std::exchange(events_, {})};
    }

    static std::optional<quint64> count(const QJsonValue& value)
    {
        const auto integer = value.toInteger(-1);
        return integer < 0 ? std::nullopt : std::optional<quint64>(quint64(integer));
    }

    static std::optional<QString> words(QString text)
    {
        return text.isEmpty() ? std::nullopt : std::optional<QString>(std::move(text));
    }

private:
    void addAuditSlots(ui::HomeMining& mining) const
    {
        if (miningRequest_.isEmpty()) return;
        std::array<qint64, 2> attempts{-1, -1};
        for (const auto& row : auditRows_) {
            const auto audit = row.toObject();
            if (audit.value("request_id").toString() != miningRequest_) continue;
            for (const auto& entry : audit.value("jobs").toArray()) {
                const auto job = entry.toObject();
                const auto slot = job.value("slot").toInteger(-1);
                const auto attempt = job.value("attempt").toInteger(-1);
                if (slot < 0 || slot >= qint64(attempts.size()) || attempt < 0 || attempt < attempts[size_t(slot)]) continue;
                attempts[size_t(slot)] = attempt;
                const auto status = job.value("state").toString();
                std::optional<QString> label;
                if (status == "passed") label = QStringLiteral("Counts match");
                else if (status == "committed") label = QStringLiteral("Answer committed");
                else if (status == "assigned") label = job.value("expired") == true ? QStringLiteral("Expired") : QStringLiteral("Assigned");
                else if (status == "failed") label = QStringLiteral("Mismatch");
                (slot == 0 ? mining.firstAudit : mining.secondAudit) = std::move(label);
            }
        }
    }

    bool eventFilter(QObject* object, QEvent* event) override
    {
        if (event->type() == QEvent::DynamicPropertyChange) {
            const auto it = watchers_.constFind(object);
            if (it != watchers_.cend()) {
                const auto read = it->constFind(static_cast<QDynamicPropertyChangeEvent*>(event)->propertyName());
                if (read != it->cend()) (*read)();
            }
        }
        return false;
    }

    static bool sameFacts(const std::vector<ui::HomeFact>& first, const std::vector<ui::HomeFact>& second)
    {
        return first.size() == second.size() && std::equal(first.begin(), first.end(), second.begin(), [](const auto& a, const auto& b) {
            return a.id == b.id && a.time == b.time && a.amount == b.amount && a.actor == b.actor && a.block == b.block
                && a.gap == b.gap && a.merit == b.merit && a.personal == b.personal && a.firstGold == b.firstGold
                && a.meritRecord == b.meritRecord;
        });
    }

    void fact(ui::HomeKind kind, const QString& id, bool silent)
    {
        auto& seen = seen_[size_t(kind)];
        if (id.isEmpty() || seen.contains(id)) return;
        seen.insert(id);
        if (homeVisible_ && !silent) events_.push_back({++serial_, kind});
    }

    ui::HomeState state_;
    ui::HomePeriod period_{ui::HomePeriod::Today};
    ui::HomeFacts news_;
    TicketHistory tickets_;
    QString tip_, ticketsTip_, ticketSourceTip_, difficultyTip_, miningRequest_;
    double difficulty_{};
    QJsonArray ticketSourceRows_, walletRows_, walletRaw_, auditRows_;
    std::shared_ptr<std::atomic_bool> ticketCancel_;
    std::weak_ptr<const void> lastAccountHistory_;
    struct DailyStanding { qint64 height; quint64 miners; };
    QMap<QDate, DailyStanding> dailyMiners_;
    const QDateTime started_{QDateTime::currentDateTimeUtc()};
    qint64 height_{-1}, auditHeight_{-1};
    std::optional<quint64> initialHeight_, goldHeight_, miners_, allRanges_;
    QDateTime walletBaseline_;
    bool walletKnown_{}, deliveryBaseline_{}, hiddenWallet_{}, homeVisible_{}, summaryVisible_{}, ticketWork_{};
    quint64 serial_{};
    std::array<QSet<QString>, 7> seen_;
    std::vector<ui::HomeEvent> events_;
    QTimer publish_;
    QHash<QObject*, QHash<QByteArray, std::function<void()>>> watchers_;
};

}
