#pragma once

#include "ui/home_ledger.h"
#include "ui/home_state.h"
#include "ui/merit_palette.h"
#include "ui/wallet_reward_wait.h"
#include "social/social_news.h"
#include "wallet/exact_rpc_money.h"

#include <QAbstractItemModel>
#include <QDynamicPropertyChangeEvent>
#include <QElapsedTimer>
#include <QEvent>
#include <QFutureWatcher>
#include <QHash>
#include <QObject>
#include <QTimer>
#include <QVariant>
#include <QtConcurrentRun>
#include <functional>
#include <utility>

namespace pgn::app {

// What Home shows. The chain's figures come from the ledger the full node keeps (home_ledger.h); the node, the wallet and
// the miner publish theirs. The feed joins the readings and asks no one by itself.
class HomeFeed final : public QObject {
public:
    explicit HomeFeed(QObject* owner = nullptr) : QObject(owner)
    {
        publish_.setSingleShot(true);
        connect(&publish_, &QTimer::timeout, this, [this] {
            published_.start();
            if (present) present();
            if (waiting_.isEmpty()) for (const auto& consume : std::exchange(asked_, {})) consume(packet(QDateTime::currentDateTimeUtc()));
        });
        connect(&ledgerRead_, &QFutureWatcher<QJsonObject>::finished, this, [this] { ledgerDone(ledgerRead_.result()); });
        answer_.setSingleShot(true);
        answer_.setInterval(5000);
        connect(&answer_, &QTimer::timeout, this, [this] { answered({}); });
    }
    ~HomeFeed() override { ledgerRead_.waitForFinished(); }

    std::function<void()> present;
    // Where the ledger is and who this person is; without a file, this computer keeps no chain.
    std::function<ui::HomeLedger::Ask()> ask;
    std::function<void()> readWallet;
    bool fullNode{true};

    void watch(QObject* source, const QList<QByteArray>& properties, const std::function<void()>& read)
    {
        if (!watchers_.contains(source)) {
            source->installEventFilter(this);
            connect(source, &QObject::destroyed, this, [this, source] { watchers_.remove(source); });
        }
        for (const auto& property : properties) watchers_[source].insert(property, read);
    }

    bool homeVisible() const { return homeVisible_; }
    bool shown() const { return homeVisible_ || summaryVisible_; }
    void show(bool home, bool summary)
    {
        const bool opened = home && !homeVisible_, seen = opened || (summary && !summaryVisible_);
        homeVisible_ = home;
        summaryVisible_ = summary;
        if (!home && !summary) { if (asked_.isEmpty()) publish_.stop(); return; }
        if (seen) readLedger();
        if (opened && readWallet) readWallet();
        publish_.start(0);
    }

    // The readings arrive in bursts while a card works: the page is told at most three times a second.
    void schedule()
    {
        if (!shown() || publish_.isActive()) return;
        publish_.start(published_.isValid() ? int(std::clamp<qint64>(330 - published_.elapsed(), 0, 330)) : 0);
    }

    // Everything is read again; the page hears of it once the slowest reading has answered.
    void refresh()
    {
        waiting_ = {QStringLiteral("ledger")};
        if (readWallet) waiting_.insert(QStringLiteral("wallet"));
        answer_.start();
        readLedger();
        if (readWallet) readWallet();
    }

    // The page as it is now, for someone who does not see it. `fresh`: after everything has been read again.
    void tell(bool fresh, std::function<void(QJsonObject)> consume)
    {
        asked_.append(std::move(consume));
        if (fresh || !ledgerAnswered_) { if (waiting_.isEmpty()) refresh(); }
        else publish_.start(0);
    }

    void readLedger()
    {
        if (!shown() && !warming && asked_.isEmpty()) return;
        if (ledgerRead_.isRunning()) { ledgerAgain_ = true; return; }
        auto question = ask ? ask() : ui::HomeLedger::Ask{};
        question.now = QDateTime::currentSecsSinceEpoch();
        question.wait = ui::walletRewardConfirmations() - 1;
        question.waitSince = ui::walletRewardConfirmationsSince();
        if (question.file.isEmpty()) return ledgerDone({});
        ledgerRead_.setFuture(QtConcurrent::run([ledger = ledger_, question] { return ledger->read(question); }));
    }
    bool warming{}; // the page is being prepared behind the loading screen

    // The block of a height, read beside the interface; empty when the ledger does not hold it.
    void findBlock(int height, std::function<void(QString)> found)
    {
        if (!ask) return found({});
        QtConcurrent::run([file = ask().file, height] { return ui::HomeLedger::blockHash(file, height); })
            .then(this, [found = std::move(found)](const QString& hash) { found(hash); });
    }

    // What this person has on the chain, read beside the interface; empty until the ledger answers.
    void readIdentity(std::function<void(QJsonObject)> consume)
    {
        if (!ask) return consume({});
        QtConcurrent::run([ledger = ledger_, question = ask()] { return ledger->identity(question); })
            .then(this, [consume = std::move(consume)](const QJsonObject& reading) { consume(reading); });
    }

    // The announcements live in `source`; they leave Home with it, unless another source has spoken since.
    void followNews(const QAbstractItemModel* source, const std::function<QVector<social::news::Row>()>& read)
    {
        news_ = source;
        connect(source, &QAbstractItemModel::modelReset, this, [this, source, read] { if (news_ == source) setNews(read()); });
        connect(source, &QObject::destroyed, this, [this, source] { if (news_ == source) news_ = nullptr, setNews({}); });
        setNews(read());
    }
    void setNews(const QVector<social::news::Row>& live)
    {
        QJsonArray all;
        for (const auto& row : live) {
            const auto& link = row.content.link;
            all.append(QJsonObject{{"text", row.content.text}, {"time", row.content.start / 1000},
                {"link", link.kind.isEmpty() ? QString{} : link.kind + u':' + link.value}, {"linkLabel", link.label()}});
        }
        notice_ = all.isEmpty() ? QJsonObject{} : all.at(0).toObject();
        if (all.size() > 1) {
            all.removeFirst();
            notice_.insert("others", all);
        }
        schedule();
    }

    void head(const QString& hash, qint64 height, const QDateTime& time, std::optional<qint64> peers, const QString& sync)
    {
        if (!hash.isEmpty() && height >= 0) {
            if (tip_ != hash) blockTime_ = {};
            tip_ = hash;
            state_.height = height;
            if (time.isValid()) blockTime_ = time;
        }
        state_.peers = peers;
        sync_ = sync.isEmpty() ? QString{} : sync.left(1) + sync.mid(1).toLower();
        schedule();
    }

    void networkIndex(const QJsonObject& index)
    {
        light_ = {};
        if (index.value("reason") != "stale")
            for (const auto& item : index.value("nodes").toArray()) {
                const auto row = item.toObject();
                if (row.value("own") != true) continue;
                if (const auto served = row.value("places").toObject().value("light").toArray().at(0); served.toInteger(-1) >= 0) light_ = served;
                break;
            }
        schedule();
    }

    void chain(const QString& name) { state_.chain = name; }

    void metrics(const QJsonObject& sample)
    {
        const auto points = sample.value("points").toArray();
        const auto point = points.isEmpty() ? QJsonObject{} : points.last().toObject();
        const auto target = point.value("merit_target_q16").toInteger(-1);
        if (target <= 0 || point.value("hash") != sample.value("bestblockhash")) return;
        difficulty_ = double(target) / 65536.;
        schedule();
    }

    void corpus(const QString& state) { corpus_ = state; } // the extra corpus of this node; empty: off

    // A graphics card this person manages, on this computer or on a linked one.
    struct Card {
        QString id, name;
        bool on{}, late{}; // late: its computer no longer says how it stands
        QJsonObject frame;           // of the ticket it works on
        std::optional<double> progress, eta;
        QJsonArray audits;           // in words, in their order
    };
    static constexpr int MostCards = 4; // what one person may mine with
    // `chosen`: the card selected in tab 01, told alone where there is room for one. `asked`: mining is switched on here.
    void mining(QVector<Card> cards, const QString& chosen, bool asked)
    {
        const auto works = [](const Card& card) { return card.on && !card.late; };
        // With more cards than there is room for, those at work come first.
        if (cards.size() > MostCards) std::stable_partition(cards.begin(), cards.end(), works);
        QJsonArray rows;
        int told = 0;
        QHash<QString, Best> best;
        for (const auto& card : std::as_const(cards).first(std::min<qsizetype>(cards.size(), MostCards))) {
            const auto number = card.frame.value("ticket_number");
            const auto ticket = number.isString() ? number.toString() : number.toInteger(-1) >= 0 ? QString::number(number.toInteger()) : QString{};
            QJsonObject row{{"id", card.id}, {"device", card.name}, {"running", works(card)}, {"ticket", ticket}, {"audits", card.audits},
                {"stage", card.frame.value("phase").toString()}};
            if (card.late) row["late"] = true;
            const bool stale = card.frame.value("source_stale") == true || card.frame.value("sample_stale") == true;
            if (stale) row["stale"] = true;
            // A card at rest keeps its last progress; one at work tells only what is measured now. Alone, it stands for
            // the mining of this computer.
            const bool atWork = works(card) || (asked && cards.size() == 1);
            if (card.progress && *card.progress >= 0 && *card.progress <= 1 && !((stale || card.late) && atWork)) row["progress"] = *card.progress;
            if (card.eta && *card.eta >= 0 && !card.late && !stale) row["eta"] = qint64(*card.eta);
            auto found = best_.value(card.id);
            if (found.ticket != ticket) found = {ticket};
            if (card.frame.value("work_role") != "audit" && card.frame.value("scopes").toObject().contains("ticket")) found = bestOf(card.frame, ticket);
            if (found.gap > 0) row["best"] = found.gap;
            if (found.merit > 0) row["merit"] = found.merit;
            static const char* const names[]{"", "Rust", "Bronze", "Silver", "Gold"};
            if (found.tier != ui::MeritTier::Ordinary) row["tier"] = names[int(found.tier)];
            best.insert(card.id, found);
            rows.append(row);
            if (card.id.compare(chosen, Qt::CaseInsensitive) == 0) told = int(rows.size()) - 1;
        }
        best_ = std::move(best);
        const bool on = asked || std::any_of(cards.cbegin(), cards.cend(), works);
        mining_ = {{"running", on}, {"cards", rows}};
        state_.mining = on;
        const auto shown = rows.isEmpty() ? QJsonObject{} : rows.at(told).toObject();
        state_.ticket = shown.value("ticket").toString();
        state_.progress = shown.contains("progress") && !shown.contains("stale") && !shown.contains("late") ? std::optional(shown.value("progress").toDouble()) : std::nullopt;
    }

    // The gaps the local check found worth submitting to the list of first occurrences.
    void candidates(const QJsonArray& pairs)
    {
        candidate_ = {};
        for (const auto& item : pairs) {
            const auto row = item.toObject();
            const auto gap = row.value("gap").toInteger();
            const auto lower = row.value("lower_prime").toString();
            if (gap <= candidate_.value("gap").toInteger() || lower.isEmpty()) continue;
            const double log = std::log(lower.left(15).toDouble()) + std::max<qsizetype>(0, lower.size() - 15) * std::log(10.);
            candidate_ = {{"gap", gap}, {"merit", gap / log}};
        }
        schedule();
    }

    template<class Account>
    void account(const Account& account, bool reset)
    {
        const auto& history = account.displayedHistory();
        const auto sums = account.displayedSums().value_or(QJsonObject{});
        unit_ = account.unit();
        hidden_ = account.amountsHidden();
        balance_ = pgn::wallet::exactAtomicField(sums, "trusted");
        immature_ = pgn::wallet::exactAtomicField(sums, "immature");
        if (reset || transfersOf_.lock() != history) {
            transfersOf_ = history;
            const auto now = QDateTime::currentSecsSinceEpoch();
            transfers_ = history ? transfers(history->rows, now - Recent) : QJsonArray{};
            exchanged_.clear();
            rewards_.clear();
            if (history) {
                for (const auto& item : transfers(history->rows, 0, 20000))
                    exchanged_[ui::HomeLedger::moment(item.toObject().value("time").toInteger(), now)] += item.toObject().value("amount").toInteger();
                if (!fullNode) rewards_ = rewards(history->rows);
            }
        }
        if (!reset) answered(QStringLiteral("wallet"));
        schedule();
    }

    // Every movement of the balance, in hundredths of a coin: [when, how much].
    QJsonArray movements(qint64 now) const
    {
        auto moves = chain_.value("matured").toArray();
        const auto add = [&](const QMap<qint64, qint64>& some) { for (auto it = some.cbegin(); it != some.cend(); ++it) moves.append(QJsonArray{it.key(), it.value()}); };
        add(exchanged_);
        if (!rewards_.isEmpty()) add(matured(rewards_, series_, ui::walletRewardConfirmations() - 1, ui::walletRewardConfirmationsSince(), now));
        return moves;
    }

    // A Light Miner keeps no chain: its wallet tells the rewards, and the blocks its gateway told, when each one joined
    // the balance.
    template<class Rows>
    static QList<std::pair<qint64, qint64>> rewards(const Rows& rows)
    {
        QList<std::pair<qint64, qint64>> out;
        size_t read = 0;
        for (const auto& line : rows) {
            if (++read > 20000) break;
            if (line.when <= 0 || line.entry.value("category").toString() != "generate") continue;
            if (const auto amount = pgn::wallet::exactAtomicField(line.entry, "amount")) out.append({line.when, ui::HomeLedger::cents(*amount)});
        }
        return out;
    }
    static QMap<qint64, qint64> matured(const QList<std::pair<qint64, qint64>>& rewards, const QJsonArray& series, int wait, qint64 waitSince, qint64 now)
    {
        QList<qint64> times;
        for (const auto& item : series) times.append(item.toArray().at(0).toInteger());
        std::sort(times.begin(), times.end());
        const int shorter = waitSince ? int(std::lower_bound(times.cbegin(), times.cend(), waitSince) - times.cbegin()) : int(times.size());
        QMap<qint64, qint64> out;
        for (const auto& [time, amount] : rewards) {
            const int block = int(std::lower_bound(times.cbegin(), times.cend(), time) - times.cbegin());
            const int joins = ui::HomeLedger::joined(block, wait, shorter);
            if (joins < times.size()) out[ui::HomeLedger::moment(times.at(joins), now)] += amount;
        }
        return out;
    }

    // Payments between people. The rewards come from the chain.
    template<class Rows>
    static QJsonArray transfers(const Rows& rows, qint64 since, size_t most = 5000)
    {
        QJsonArray out;
        QHash<QString, int> places;
        size_t read = 0;
        for (const auto& line : rows) {
            const QJsonObject& row = line.entry;
            if (++read > most || (line.when > 0 && line.when < since && out.size() >= 12)) break;
            const auto category = row.value("category").toString(), id = row.value("txid").toString();
            const auto amount = pgn::wallet::exactAtomicField(row, "amount");
            const bool sent = category == "send";
            if ((!sent && category != "receive") || !amount || id.isEmpty() || line.when <= 0) continue;
            if (row.value("abandoned") == true || row.value("confirmations").toInteger() < (sent ? 0 : 1)) continue;
            // The fee is told on each output of a payment and paid once.
            const auto fee = sent && !places.contains(id) ? pgn::wallet::exactAtomicField(row, "fee").value_or(0) : 0;
            const auto cents = ui::HomeLedger::cents(*amount + fee);
            if (const auto place = places.constFind(id); place != places.cend()) {
                auto one = out[*place].toObject();
                const auto total = one.value("amount").toInteger() + cents;
                one["amount"] = total;
                one["tier"] = total < 0 ? "Sent" : "Received";
                out[*place] = one;
                continue;
            }
            places.insert(id, int(out.size()));
            out.append(QJsonObject{{"key", id}, {"txid", id}, {"time", line.when}, {"tier", sent ? "Sent" : "Received"}, {"amount", cents}, {"count", 1}});
        }
        return out;
    }

    // A Light Miner keeps no chain: its gateway tells the tickets settled by each block.
    void receiveTickets(const QJsonArray& rows)
    {
        if (fullNode) return;
        series_ = rows;
        const auto now = QDateTime::currentSecsSinceEpoch();
        auto periods = spans(rows, now);
        if (periods.size() == 3 && !own_.isEmpty()) {
            auto all = periods.at(2).toObject();
            all["mine"] = own_.value("mine"); all["found"] = own_.value("found");
            periods[2] = all;
        }
        chain_ = {{"spans", periods}, {"from", ui::HomeLedger::windowStart(now)}};
        schedule();
    }
    // What the ranking of the network says of this person since the first block, for a Light Miner.
    void receiveOwn(const QJsonObject& totals)
    {
        if (fullNode || totals.isEmpty() || totals == own_) return;
        own_ = totals;
        if (!series_.isEmpty()) receiveTickets(QJsonArray(series_));
    }
    static QJsonArray spans(const QJsonArray& rows, qint64 now)
    {
        struct Span { std::array<qint64, 24> hours{}; qint64 ranges{}, blocks{}; };
        std::array<Span, 3> found;
        const auto since = ui::HomeLedger::windowStart(now);
        for (const auto& item : rows) {
            const auto row = item.toArray();
            const auto time = row.at(0).toInteger(-1), settled = row.at(1).toInteger(-1);
            if (time <= 0 || settled < 0) return {};
            const auto add = [&](Span& span, qint64 start) { span.hours[size_t(std::max<qint64>(0, time - start) / 3600 % 24)] += settled; span.ranges += settled; ++span.blocks; };
            add(found[2], 0);
            if (time >= since) add(found[0], since);
            else if (time >= since - 86400) add(found[1], since - 86400);
        }
        QJsonArray out;
        for (const auto& span : found) {
            QJsonArray hours;
            for (const auto value : span.hours) hours.append(value);
            out.append(QJsonObject{{"ranges", span.ranges}, {"blocks", span.blocks}, {"hours", hours}});
        }
        return out;
    }

    ui::HomeState summary(const QDateTime& now) const
    {
        auto out = state_;
        const auto time = blockTime_.isValid() ? blockTime_ : QDateTime{};
        if (time.isValid() && time <= now) out.blockAge = time.secsTo(now);
        if (light_.isDouble()) out.light = light_.toInteger();
        if (const auto last24 = chain_.value("spans").toArray().at(0).toObject(); !last24.isEmpty()) {
            out.tickets = last24.value("ranges").toInteger();
            out.blocks = last24.value("blocks").toInteger();
            for (const auto& value : last24.value("hours").toArray()) out.hours.append(value.toInteger());
            out.firstHour = int(chain_.value("from").toInteger() / 3600 % 24);
        }
        if (const auto last = chain_.value("golds").toArray().at(0).toObject(); !last.isEmpty()) {
            QStringList words{QStringLiteral("Gap %L1").arg(last.value("gap").toInteger())};
            if (last.contains("merit")) words << QStringLiteral("merit %1").arg(last.value("merit").toDouble(), 0, 'f', 2);
            if (const auto name = last.value("name").toString(); !name.isEmpty()) words << name;
            out.gold = words.join(QStringLiteral(" · "));
        }
        return out;
    }

    QJsonObject packet(const QDateTime& at)
    {
        const auto now = at.toSecsSinceEpoch();
        // A new hour has begun: the last 24 hours start one hour later.
        if (ledgerHour_ > 0 && ledgerHour_ != now / 3600) {
            ledgerHour_ = now / 3600;
            fullNode ? readLedger() : receiveTickets(series_);
        }
        const auto height = std::max(state_.height.value_or(-1), chain_.value("height").toInteger(-1));
        QJsonObject node{{"full", fullNode}, {"chain", state_.chain}, {"sync", sync_}, {"light", light_}};
        if (state_.peers) node["peers"] = *state_.peers;
        if (!corpus_.isEmpty()) node["extra"] = corpus_;
        QJsonObject wallet{{"hidden", hidden_}};
        QJsonArray payments;
        if (!hidden_ && balance_) {
            wallet["balance"] = ui::HomeLedger::cents(*balance_);
            if (immature_) wallet["immature"] = ui::HomeLedger::cents(*immature_);
            wallet["wait"] = ui::walletRewardConfirmations() - 1;
            wallet["moves"] = movements(now);
            payments = joined(chain_.value("payments").toArray(), transfers_);
        }
        QJsonObject out{{"now", now}, {"unit", unit_.isEmpty() ? QStringLiteral("PGN") : unit_}, {"mining", mining_}, {"node", node},
            {"wallet", wallet}, {"payments", payments}, {"chain", chain_}};
        if (height >= 0) out["height"] = height;
        if (const auto value = difficulty_ > 0 ? difficulty_ : chain_.value("difficulty").toDouble(); value > 0) out["difficulty"] = value;
        if (!notice_.isEmpty()) out["notice"] = notice_;
        if (!candidate_.isEmpty()) out["candidate"] = candidate_;
        if (ledgerAnswered_) out["read"] = true;
        if (std::exchange(refreshed_, false)) out["refreshed"] = true;
        return out;
    }

private:
    struct Best { QString ticket; qint64 gap{}; double merit{}; ui::MeritTier tier{ui::MeritTier::Ordinary}; }; // merit: that of the largest gap
    Best bestOf(const QJsonObject& frame, const QString& ticket) const
    {
        Best out{ticket};
        const auto wanted = frame.value("target_merit").toDouble(difficulty_);
        const auto target = wanted > 0 ? std::optional(wanted) : std::nullopt;
        for (const auto& item : frame.value("scopes").toObject().value("ticket").toObject().value("best").toArray()) {
            const auto row = item.toObject();
            const auto told = row.value("merit");
            const auto merit = told.isString() ? told.toString().toDouble() : told.toDouble();
            if (const auto gap = row.value("gap").toInteger(); gap > out.gap) { out.gap = gap; out.merit = merit; }
            out.tier = std::max(out.tier, ui::meritTier(merit, target));
        }
        return out;
    }
    QString corpus_;
    QHash<QString, Best> best_; // kept while the card computes the audits of the same ticket
    static constexpr qint64 Recent = 50 * 3600; // the payments told one by one

    static QJsonArray joined(const QJsonArray& rewards, const QJsonArray& transfers)
    {
        QList<QJsonObject> rows;
        for (const auto* list : {&rewards, &transfers}) for (const auto& item : *list) rows.append(item.toObject());
        std::stable_sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.value("time").toInteger() > b.value("time").toInteger(); });
        QJsonArray out;
        for (const auto& row : rows) if (out.size() < 12) out.append(row);
        return out;
    }

    void ledgerDone(const QJsonObject& reading)
    {
        ledgerAnswered_ = true;
        // A ledger being rebuilt has nothing to say yet: the last figures stay.
        if (!reading.isEmpty()) {
            chain_ = reading;
            ledgerHour_ = QDateTime::currentSecsSinceEpoch() / 3600;
        }
        if (std::exchange(ledgerAgain_, false)) return readLedger();
        answered(QStringLiteral("ledger"));
        schedule();
    }
    void answered(const QString& reading)
    {
        if (waiting_.isEmpty()) return;
        if (reading.isEmpty()) waiting_.clear();
        else waiting_.remove(reading);
        if (!waiting_.isEmpty()) return;
        answer_.stop();
        refreshed_ = true;
        publish_.start(0);
    }

    bool eventFilter(QObject* object, QEvent* event) override
    {
        if (event->type() == QEvent::DynamicPropertyChange)
            if (const auto it = watchers_.constFind(object); it != watchers_.cend())
                if (const auto read = it->value(static_cast<QDynamicPropertyChangeEvent*>(event)->propertyName())) read();
        return false;
    }

    const void* news_{};
    ui::HomeState state_;
    QJsonObject chain_, mining_, notice_, candidate_;
    QJsonArray transfers_, series_;
    QMap<qint64, qint64> exchanged_; // every payment between people, for the balance curve
    QList<std::pair<qint64, qint64>> rewards_; // of a Light Miner: when, how much
    QJsonObject own_;
    QJsonValue light_;
    std::weak_ptr<const void> transfersOf_;
    std::optional<qint64> balance_, immature_;
    QString tip_, sync_, unit_;
    QDateTime blockTime_;
    double difficulty_{};
    qint64 ledgerHour_{};
    bool hidden_{}, homeVisible_{}, summaryVisible_{}, ledgerAgain_{}, ledgerAnswered_{}, refreshed_{};
    const std::shared_ptr<ui::HomeLedger> ledger_ = std::make_shared<ui::HomeLedger>();
    QFutureWatcher<QJsonObject> ledgerRead_;
    QSet<QString> waiting_;
    QList<std::function<void(QJsonObject)>> asked_;
    QTimer publish_, answer_;
    QElapsedTimer published_;
    QHash<QObject*, QHash<QByteArray, std::function<void()>>> watchers_;
};

}
