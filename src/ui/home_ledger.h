#pragma once
// What Home says of the chain, read in the file where the full node keeps every block, report and reward (reward_store.h).
// The file is there before the node answers: Home opens with its figures, whatever tab was opened before.
#include "ui/reward_sqlite.h"
#include "wallet/currency_units.h"

#include <QDateTime>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QStringList>
#include <QTimeZone>
#include <QVariantHash>
#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <optional>
#include <vector>

namespace pgn::ui {

class HomeLedger {
public:
    struct Ask {
        QString file;
        QStringList own;    // the scripts this person is paid with
        QStringList wallet; // those of the wallet on screen: its balance and its payments
        QVariantHash names; // the public name behind a script
        qint64 now{};       // Unix seconds
        int wait{100};      // blocks above a reward before it joins the balance (wallet_reward_wait.h)
        qint64 waitSince{}; // the median time of the chain from which they are fewer than 100; 0: they are 100
        friend bool operator==(const Ask&, const Ask&) = default;
    };
    // Home counts the last 24 hours, the one in progress included: at midnight nothing falls back to zero.
    static constexpr qint64 windowStart(qint64 now) { return now / 3600 * 3600 - 23 * 3600; }

    // Amounts are in hundredths of a coin, exact in a page's numbers for the whole life of the chain.
    static qint64 cents(qint64 atomic) { return atomic / (wallet::AtomicUnitsPerCoin / 100); }
    // The balance curve goes back to the first reward: the older a movement, the wider the slice of time it is told in.
    static qint64 moment(qint64 time, qint64 now)
    {
        const auto age = now - time;
        const qint64 slice = age <= 50 * 3600 ? 1 : age <= 8 * 86400 ? 3600 : age <= 60 * 86400 ? 6 * 3600 : 86400;
        return time - time % slice + slice - 1;
    }
    // The block at which a reward joins the balance: its hundredth above, or the end of the shorter wait once it holds.
    static int joined(int reward, int wait, int shorter) { return std::min(reward + 100, std::max(reward + wait, shorter)); }

    // The block of a height, for the Explorer.
    static QString blockHash(const QString& file, int height)
    {
        const auto opened = open(file);
        const rewards::SqlBase base(opened.get());
        Query q(base);
        q.prepare("SELECT hash FROM block WHERE height=?");
        q.addBindValue(height);
        return q.exec() && q.next() ? q.value(0).toString() : QString{};
    }

    // What this person has on the chain since its first block, whichever computer mined it: for the Number Lens.
    // `blocks` are the heights of its Golds, `tickets` the numbers of its ranges: a block publishes gaps of every miner.
    QJsonObject identity(const Ask& ask) const
    {
        const auto opened = open(ask.file);
        rewards::SqlBase base(opened.get());
        if (ask.own.isEmpty() || !base.transaction()) return {};
        const QVariantList own(ask.own.cbegin(), ask.own.cend());
        const auto mine = QStringLiteral("owner IN(") + QStringList(own.size(), "?").join(',') + ')';
        const auto numbers = [&](const QString& sql) {
            Query q(base);
            q.prepare(sql + mine);
            for (const auto& owner : own) q.addBindValue(owner);
            QJsonArray found;
            if (q.exec()) while (q.next()) found.append(q.value(0).toLongLong());
            return found;
        };
        const auto golds = numbers("SELECT height FROM award WHERE grp=0 AND ");
        QJsonObject out{{"golds", golds.size()}, {"blocks", golds}, {"ranges", numbers("SELECT COUNT(*) FROM report WHERE ").at(0)},
            {"rosettes", numbers("SELECT COUNT(*) FROM award WHERE grp=1 AND ").at(0)},
            {"tickets", numbers("SELECT ticket_number FROM report WHERE ticket_number<>'' AND ")}};
        if (const auto row = oneFact(base, ask, "grp<2 AND " + mine + " ORDER BY gap DESC,merit DESC", own)) out["longest"] = *row;
        if (const auto row = oneFact(base, ask, "grp<2 AND " + mine + " ORDER BY merit DESC,gap DESC", own)) out["best"] = *row;
        // The Gold target of every ticket, x 65536: a rosette is Silver, Bronze or Rust by its distance below it.
        QJsonArray targets;
        Query t(base);
        if (t.exec("SELECT ticket_number,CASE WHEN target>0 THEN target ELSE (SELECT b.target FROM block b WHERE b.height=target_height) END "
                   "FROM report WHERE ticket_number<>''"))
            while (t.next())
                if (t.value(1).toLongLong() > 0) targets.append(QJsonArray{t.value(0).toLongLong(), t.value(1).toLongLong()});
        out["targets"] = targets;
        // The time of each block, by height: the Lens says a delay in minutes, never in blocks.
        QJsonArray times;
        Query q(base);
        if (q.exec("SELECT height,time FROM block ORDER BY height"))
            while (q.next()) {
                while (times.size() < q.value(0).toLongLong()) times.append(QJsonValue());
                times.append(q.value(1).toLongLong());
            }
        out["times"] = times;
        base.rollback();
        return out;
    }

    // Empty when the file cannot be read. One reading at a time.
    QJsonObject read(const Ask& ask)
    {
        const auto opened = open(ask.file);
        rewards::SqlBase base(opened.get());
        // One transaction: every figure is of the same block.
        if (!base.transaction()) return {};
        auto out = readAll(base, ask);
        base.rollback();
        return out;
    }

private:
    using Query = rewards::SqlQuery;
    // Read only: the Explorer writes this file.
    static std::unique_ptr<sqlite3, int (*)(sqlite3*)> open(const QString& file)
    {
        sqlite3* raw{};
        const bool opened = sqlite3_open_v2(file.toUtf8().constData(), &raw, SQLITE_OPEN_READONLY | SQLITE_OPEN_NOMUTEX, nullptr) == SQLITE_OK;
        std::unique_ptr<sqlite3, int (*)(sqlite3*)> base(raw, sqlite3_close);
        if (opened) sqlite3_busy_timeout(raw, 1000);
        else base.reset();
        return base;
    }
    struct Best { quint64 gap{}; QJsonObject row; };
    struct Span {
        QHash<QString, qint64> ranges;
        std::array<qint64, 24> hours{};
        std::array<qint64, 4> found{}; // Golds, Silvers, Bronzes and Rusts of this person
        qint64 issued{}, earned{}, blocks{}, proofs{};
        Best gap, personal;
        void add(const Span& other)
        {
            for (auto it = other.ranges.cbegin(); it != other.ranges.cend(); ++it) ranges[it.key()] += it.value();
            for (size_t i = 0; i < hours.size(); ++i) hours[i] += other.hours[i];
            for (size_t i = 0; i < found.size(); ++i) found[i] += other.found[i];
            issued += other.issued; earned += other.earned; blocks += other.blocks; proofs += other.proofs;
            if (other.gap.gap > gap.gap) gap = other.gap;
            if (other.personal.gap > personal.gap) personal = other.personal;
        }
    };

    static QString tier(int kind)
    {
        switch (kind) {
        case 0: case 1: return QStringLiteral("Gold");
        case 2: return QStringLiteral("Silver");
        case 3: return QStringLiteral("Bronze");
        case 4: return QStringLiteral("Rust");
        default: return QStringLiteral("Audit");
        }
    }
    static qint64 number(const rewards::SqlBase& base, const char* sql, std::initializer_list<QVariant> values)
    {
        Query q(base);
        q.prepare(QString::fromLatin1(sql));
        for (const auto& value : values) q.addBindValue(value);
        return q.exec() && q.next() ? q.value(0).toLongLong() : 0;
    }
    QJsonObject person(const Ask& ask, const QString& owner, QJsonObject row = {}) const
    {
        row["owner"] = owner;
        row["name"] = ask.names.value(owner).toString();
        row["mine"] = ask.own.contains(owner);
        return row;
    }
    // The ticket of a Gold is known by its report, not by its reward.
    static QString ticketOf(const rewards::SqlBase& base, const QString& number, const QString& request)
    {
        if (!number.isEmpty() || request.isEmpty()) return number;
        Query q(base);
        q.prepare("SELECT ticket_number FROM report WHERE request=? OR ticket_request=? LIMIT 1");
        q.addBindValue(request); q.addBindValue(request);
        return q.exec() && q.next() ? q.value(0).toString() : QString{};
    }
    static constexpr auto Facts = "height,time,kind,owner,request,ticket_number,gap,lower,merit,best";
    QJsonObject fact(const rewards::SqlBase& base, const Ask& ask, const Query& q) const
    {
        QJsonObject row{{"block", q.value(0).toInt()}, {"time", q.value(1).toLongLong()}, {"tier", tier(q.value(2).toInt())},
            {"gap", q.value(6).toLongLong()}, {"lower", q.value(7).toString()}};
        if (const auto ticket = ticketOf(base, q.value(5).toString(), q.value(4).toString()); !ticket.isEmpty()) row["ticket"] = ticket;
        if (!q.value(8).isNull()) row["merit"] = q.value(8).toDouble();
        if (!q.value(9).isNull()) row["best"] = q.value(9).toDouble();
        return person(ask, q.value(3).toString(), std::move(row));
    }
    std::optional<QJsonObject> oneFact(const rewards::SqlBase& base, const Ask& ask, const QString& rest, const QVariantList& values = {}) const
    {
        Query q(base);
        if (!q.prepare(QStringLiteral("SELECT ") + Facts + " FROM award WHERE " + rest + " LIMIT 1")) return {};
        for (const auto& value : values) q.addBindValue(value);
        return q.exec() && q.next() ? std::optional(fact(base, ask, q)) : std::nullopt;
    }

    // The blocks from `from`, included, to `to`, excluded; their hours are told from `start`, a whole hour.
    Span span(const rewards::SqlBase& base, const Ask& ask, int from, int to, qint64 start = 0) const
    {
        Span out;
        if (to <= from) return out;
        out.blocks = number(base, "SELECT COUNT(*) FROM block WHERE height>=? AND height<?", {from, to});
        out.issued = number(base, "SELECT SUM(coin) FROM summary WHERE height>=? AND height<?", {from, to});
        out.proofs = number(base, "SELECT COUNT(*) FROM report r JOIN audited a ON a.request=r.request WHERE r.height>=? AND r.height<?", {from, to});
        Query q(base);
        q.prepare("SELECT r.owner,((b.time-?)/3600)%24,COUNT(*) FROM report r JOIN block b ON b.height=r.height WHERE r.height>=? AND r.height<? GROUP BY 1,2");
        q.addBindValue(start); q.addBindValue(from); q.addBindValue(to);
        if (q.exec()) while (q.next()) {
            const auto n = q.value(2).toLongLong();
            const auto owner = q.value(0).toString();
            const auto hour = size_t(std::clamp(q.value(1).toInt(), 0, 23));
            out.ranges[owner] += n;
            out.hours[hour] += n;
        }
        const auto best = [&](const QString& owner) {
            Best found;
            QVariantList values{from, to};
            if (!owner.isEmpty()) values << owner;
            if (const auto row = oneFact(base, ask, QStringLiteral("grp<2 AND height>=? AND height<?") + (owner.isEmpty() ? "" : " AND owner=?") + " ORDER BY gap DESC,merit DESC", values)) {
                found.gap = quint64(row->value("gap").toInteger());
                found.row = *row;
            }
            return found;
        };
        out.gap = best({});
        for (const auto& owner : ask.own) {
            out.earned += number(base, "SELECT SUM(coin) FROM award WHERE owner=? AND height>=? AND height<?", {owner, from, to});
            if (auto mine = best(owner); mine.gap > out.personal.gap) out.personal = std::move(mine);
            Query tiers(base);
            tiers.prepare("SELECT kind,COUNT(*) FROM award WHERE owner=? AND height>=? AND height<? AND grp<2 AND kind<5 GROUP BY kind");
            tiers.addBindValue(owner); tiers.addBindValue(from); tiers.addBindValue(to);
            if (tiers.exec()) while (tiers.next()) out.found[size_t(std::clamp(tiers.value(0).toInt() - 1, 0, 3))] += tiers.value(1).toLongLong();
        }
        return out;
    }
    static QJsonObject json(const Span& span, const Ask& ask)
    {
        qint64 ranges = 0, mine = 0;
        for (auto it = span.ranges.cbegin(); it != span.ranges.cend(); ++it) {
            ranges += it.value();
            if (ask.own.contains(it.key())) mine += it.value();
        }
        QJsonArray hours, found;
        for (const auto value : span.hours) hours.append(value);
        for (const auto value : span.found) found.append(value);
        QJsonObject out{{"ranges", ranges}, {"miners", people(ask, span.ranges)}, {"issued", cents(span.issued)},
            {"blocks", span.blocks}, {"proofs", span.proofs}, {"hours", hours}};
        if (!ask.own.isEmpty()) { out["mine"] = mine; out["found"] = found; out["earned"] = cents(span.earned); }
        if (span.gap.gap) out["gap"] = span.gap.row;
        if (span.personal.gap) out["personal"] = span.personal.row;
        return out;
    }
    // The first block, from `from` on, whose median time (its own and the ten before it) has reached `since`.
    static int firstMedianSince(const QHash<int, qint64>& times, int from, int height, qint64 since)
    {
        for (int at = from; at <= height; ++at) {
            std::vector<qint64> eleven;
            for (int one = std::max(at - 10, 0); one <= at; ++one) if (times.contains(one)) eleven.push_back(times.value(one));
            std::sort(eleven.begin(), eleven.end());
            if (!eleven.empty() && eleven[eleven.size() / 2] >= since) return at;
        }
        return height + 1;
    }
    static int firstSince(const rewards::SqlBase& base, qint64 time, int none)
    {
        Query q(base);
        q.prepare("SELECT MIN(height) FROM block WHERE time>=?");
        q.addBindValue(time);
        return q.exec() && q.next() && !q.value(0).isNull() ? q.value(0).toInt() : none;
    }

    QJsonObject readAll(const rewards::SqlBase& base, const Ask& ask)
    {
        Query tip(base);
        if (!tip.exec("SELECT height,time,target FROM block ORDER BY height DESC LIMIT 1") || !tip.next()) return {};
        const int height = tip.value(0).toInt(), end = height + 1;
        QJsonObject out{{"height", height}, {"tipTime", tip.value(1).toLongLong()}, {"difficulty", tip.value(2).toLongLong() / 65536.}};
        const qint64 since = windowStart(ask.now);
        const int start = firstSince(base, since, end), startBefore = std::min(firstSince(base, since - 86400, start), start);

        // What is older no longer changes: it is counted once, then only what leaves the two windows is added to it.
        // Another chain that replaced it is counted anew.
        const auto seal = [&](int height) {
            Query mark(base);
            mark.prepare("SELECT hash FROM block WHERE height=?");
            mark.addBindValue(height);
            return mark.exec() && mark.next() ? mark.value(0).toString() : QString{};
        };
        const bool same = pastFile_ == ask.file && pastOwn_ == ask.own && pastNames_ == ask.names && pastEnd_ >= 0 && pastEnd_ <= startBefore && pastSeal_ == seal(pastEnd_ - 1);
        if (!same) { past_ = {}; pastEnd_ = 0; }
        if (!same || pastEnd_ != startBefore) {
            past_.add(span(base, ask, pastEnd_, startBefore));
            pastFile_ = ask.file; pastOwn_ = ask.own; pastNames_ = ask.names; pastEnd_ = startBefore; pastSeal_ = seal(startBefore - 1);
        }
        for (const auto& owner : ask.own)
            if (const auto name = ask.names.value(owner).toString(); !name.isEmpty()) { out["name"] = name; break; }
        const auto now = span(base, ask, start, end, since), before = span(base, ask, startBefore, start, since - 86400);
        // All days are told by hour of the day, UTC.
        const auto byClock = [&](Span span) { std::rotate(span.hours.begin(), span.hours.end() - since / 3600 % 24, span.hours.end()); return span; };
        auto all = past_;
        all.add(byClock(before));
        all.add(byClock(now));
        out["from"] = since;
        out["spans"] = QJsonArray{json(now, ask), json(before, ask), json(all, ask)};

        out["ranks"] = ranks(base, ask, firstSince(base, ask.now - 7 * 86400, end), end);
        // The chain's own headlines.
        if (auto row = oneFact(base, ask, QStringLiteral("grp=0 AND best IS NOT NULL AND merit>best AND merit>=30.0 ORDER BY height DESC"))) {
            // The record it beat, with its own gap.
            if (const auto before = oneFact(base, ask, QStringLiteral("grp=0 AND height<? ORDER BY merit DESC"), {row->value("block").toInt()})) row->insert("bestGap", before->value("gap"));
            out["record"] = *row;
        }
        if (const auto row = oneFact(base, ask, QStringLiteral("grp=0 AND first=1 ORDER BY height DESC,position"))) out["first"] = *row;
        QJsonArray golds;
        Query q(base);
        q.prepare(QStringLiteral("SELECT ") + Facts + " FROM award WHERE grp=0 ORDER BY height DESC,position LIMIT 60");
        if (q.exec()) while (q.next()) golds.append(fact(base, ask, q));
        out["golds"] = golds;
        if (!golds.isEmpty()) {
            const auto latest = golds.first().toObject();
            int streak = 0;
            for (const auto& row : golds) { if (row.toObject().value("owner") != latest.value("owner")) break; ++streak; }
            if (streak >= 3) { auto row = latest; row["count"] = streak; out["streak"] = row; }
        }

        payments(base, ask, height, out);
        return out;
    }
    // The computers of the person count as one miner.
    static qsizetype people(const Ask& ask, const auto& byOwner)
    {
        const auto mine = std::count_if(ask.own.cbegin(), ask.own.cend(), [&](const QString& owner) { return byOwner.contains(owner); });
        return byOwner.size() - std::max<qsizetype>(0, mine - 1);
    }
    // The ranges of the last seven days, as the Leaderboard orders them, then the Golds.
    QJsonArray ranks(const rewards::SqlBase& base, const Ask& ask, int from, int end) const
    {
        struct Row { QString owner; qint64 golds{}, ranges{}; };
        QHash<QString, Row> rows;
        Query q(base);
        q.prepare("SELECT owner,COUNT(*) FROM award WHERE grp=0 AND height>=? AND height<? GROUP BY owner");
        q.addBindValue(from); q.addBindValue(end);
        if (q.exec()) while (q.next()) rows[q.value(0).toString()].golds = q.value(1).toLongLong();
        q.prepare("SELECT owner,COUNT(*) FROM report WHERE height>=? AND height<? GROUP BY owner");
        q.addBindValue(from); q.addBindValue(end);
        if (q.exec()) while (q.next()) rows[q.value(0).toString()].ranges = q.value(1).toLongLong();
        QString main;  // the address of the person that mined the most carries what all of them did
        for (const auto& owner : ask.own) if (rows.contains(owner) && (main.isEmpty() || rows[owner].ranges > rows[main].ranges)) main = owner;
        for (const auto& owner : ask.own) if (owner != main && rows.contains(owner)) {
            const auto other = rows.take(owner);
            rows[main].golds += other.golds;
            rows[main].ranges += other.ranges;
        }
        QVector<Row> sorted;
        for (auto it = rows.cbegin(); it != rows.cend(); ++it) { auto row = it.value(); row.owner = it.key(); sorted.append(row); }
        std::sort(sorted.begin(), sorted.end(), [](const Row& a, const Row& b) {
            return a.ranges != b.ranges ? a.ranges > b.ranges : a.golds != b.golds ? a.golds > b.golds : a.owner < b.owner;
        });
        QJsonArray out;
        for (int i = 0; i < sorted.size() && i < 100; ++i)
            out.append(person(ask, sorted[i].owner, {{"rank", i + 1}, {"golds", sorted[i].golds}, {"ranges", sorted[i].ranges}}));
        return out;
    }
    void payments(const rewards::SqlBase& base, const Ask& ask, int height, QJsonObject& out) const
    {
        constexpr auto Grouped = "SELECT height,time,kind,ticket_number,request,SUM(coin),COUNT(*),owner FROM (SELECT * FROM award WHERE %1 ORDER BY height DESC,position LIMIT 400)"
            " GROUP BY height,kind,ticket_number,owner ORDER BY height DESC,kind,ticket_number LIMIT 12";
        const auto row = [&](const Query& q) {
            const auto block = q.value(0).toInt();
            const auto name = tier(q.value(2).toInt());
            const auto ticket = ticketOf(base, q.value(3).toString(), q.value(2).toInt() == 5 ? QString{} : q.value(4).toString());
            QJsonObject one{{"key", QStringLiteral("%1-%2-%3").arg(block).arg(name, ticket)}, {"block", block}, {"time", q.value(1).toLongLong()},
                {"tier", name}, {"amount", cents(q.value(5).toLongLong())}, {"count", q.value(6).toInt()}, {"mature", block + ask.wait <= height}};
            if (!ticket.isEmpty()) one["ticket"] = ticket;
            return person(ask, q.value(7).toString(), std::move(one));
        };
        std::vector<QJsonObject> rows;
        QHash<qint64, qint64> matured;
        constexpr int matureFrom = 1;
        QHash<int, qint64> times;
        Query blocks(base);
        blocks.prepare("SELECT height,time FROM block WHERE height>=?");
        blocks.addBindValue(0);
        if (blocks.exec()) while (blocks.next()) times[blocks.value(0).toInt()] = blocks.value(1).toLongLong();
        // Held before the first block looked at, the shorter wait is that of every reward here.
        int shorter = ask.waitSince ? firstMedianSince(times, matureFrom - 1, height, ask.waitSince) : height + 1;
        if (shorter < matureFrom) shorter = 0;
        for (const auto& owner : ask.wallet) {
            Query q(base);
            q.prepare(QString::fromLatin1(Grouped).arg("owner=?"));
            q.addBindValue(owner);
            if (q.exec()) while (q.next()) rows.push_back(row(q));
            // A reward joins the balance when the last block of its wait arrives.
            q.prepare("SELECT height,SUM(coin) FROM award WHERE owner=? AND height>=? AND height<=? GROUP BY height");
            q.addBindValue(owner); q.addBindValue(matureFrom - 100); q.addBindValue(height - ask.wait);
            if (q.exec()) while (q.next())
                if (const auto joins = joined(q.value(0).toInt(), ask.wait, shorter); joins >= matureFrom && joins <= height)
                    matured[moment(times.value(joins), ask.now)] += cents(q.value(1).toLongLong());
        }
        std::stable_sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.value("block").toInt() > b.value("block").toInt(); });
        QJsonArray paid, moves;
        for (const auto& one : rows) if (paid.size() < 12) paid.append(one);
        for (auto it = matured.cbegin(); it != matured.cend(); ++it) moves.append(QJsonArray{it.key(), it.value()});
        out["payments"] = paid;
        out["matured"] = moves;
        // The headline: this person's latest rosette or Gold, else the latest Gold of the chain.
        for (const auto& one : rows) if (one.value("tier") != "Audit") { out["paid"] = one; return; }
        Query q(base);
        q.prepare(QString::fromLatin1(Grouped).arg("grp=0"));
        if (q.exec() && q.next()) out["paid"] = row(q);
    }

    Span past_;
    QString pastFile_, pastSeal_;
    QStringList pastOwn_;
    QVariantHash pastNames_;
    int pastEnd_{-1};
};

} // namespace pgn::ui
