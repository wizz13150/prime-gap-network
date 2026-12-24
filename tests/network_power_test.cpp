// The power of the cards at work: every case Alex named, then the real tickets of the night of 23 December 2026.
#include "ui/network_power.h"
#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimeZone>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>

using namespace pgn::ui;
namespace {
constexpr double Range = 250e12;
constexpr qint64 Day = 1798200000; // after the two hour reservations
void require(bool ok, const char* what)
{
    if (!ok) throw std::runtime_error(what);
}
void near(std::optional<double> value, double wanted, double part, const char* what)
{
    if (!value || std::abs(*value / wanted - 1.) > part)
        throw std::runtime_error(std::string(what) + ": " + (value ? std::to_string(*value / 1e12) : "no reading") + " T for " +
                                 std::to_string(wanted / 1e12));
}
std::optional<double> at(const QVector<RangeStart>& starts, qint64 now, qint64 time, qint64 since = 0)
{
    return workingPower(starts, since, now, {time}).front();
}
// What a node knows at this moment of a card that starts one range after the other. ahead: it holds its next ticket.
void card(QVector<RangeStart>& out, const QString& miner, qint64 from, qint64 to, qint64 each, qint64 now, bool ahead = false)
{
    for (qint64 start = from; start < to && start <= now; start += each) {
        out.append({miner, start, Range, start + each <= now});
        if (ahead && start == from) out.append({miner, start + 2, Range, start + 2 * each <= now});
        else if (ahead) out.last().finished = start + 2 * each <= now;
    }
}

void cases()
{
    const qint64 now = Day + 6 * 3600;
    // No data at all is no reading, never 0.
    require(!at({}, now, now), "An empty list was read as a speed");
    require(!at({{"a", 0, Range, true}, {"a", now - 60, 0., true}, {"", now - 60, Range, true}}, now, now),
            "Tickets without a miner, an hour or a length were read as a speed");

    // One card at a steady pace is its own speed, at every second of its work.
    QVector<RangeStart> steady;
    card(steady, "a", Day, now, 187, now);
    for (qint64 time = Day; time <= now; time += 61) near(at(steady, now, time), Range / 187, .001, "A steady card must read steady");

    // A new card with a single ticket: its speed is not known yet. Alone, no reading; beside others, their speed only.
    require(!at({{"new", now - 100, Range, false}}, now, now), "A first ticket was given a speed");
    auto joined = steady;
    joined.append({"new", now - 100, Range, false});
    near(at(joined, now, now), Range / 187, .001, "A first ticket changed the speed of the others");
    // It counts from its first finished range.
    QVector<RangeStart> second;
    card(second, "new", now - 301, now, 300, now);
    near(at(second, now, now), Range / 300, .001, "One finished range and the next start tell the speed");

    // A miner that opens takes a ticket per card and the next one of each: those seconds are not a speed.
    for (const int cards : {1, 2, 4})
        for (const bool ahead : {false, true})
            for (qint64 age = 0; age <= 3 * 3600; age += 7) {
                QVector<RangeStart> burst;
                const qint64 open = now - age;
                for (int k = 0; k < cards; ++k) card(burst, "a", open + k, now + 1, 300, now, ahead);
                const auto read = at(burst, now, now);
                if (age < 300) require(!read, "Tickets taken in one go were read as ranges computed");
                else if (read) require(*read <= cards * Range / 300 * 1.12, "Opening a miner drew a peak");
                if (age > 1800) near(read, cards * Range / 300, .12, "Several cards of one identity must add up");
            }
    // Cards of different speeds under one identity.
    QVector<RangeStart> mixed;
    card(mixed, "a", Day, now, 100, now);
    card(mixed, "a", Day + 31, now, 289, now);
    card(mixed, "a", Day + 57, now, 1200, now);
    for (qint64 time = now - 7200; time <= now; time += 61)
        near(at(mixed, now, time), Range / 100 + Range / 289 + Range / 1200, .05, "Three cards of one identity must add up");

    // A card that leaves is counted until two of its ranges are missing, then no more. Nobody left reads 0.
    const qint64 left = now - 7200;
    for (const qint64 later : {0, 400, 700}) {
        QVector<RangeStart> gone;
        card(gone, "a", Day, left, 187, left + later);
        near(at(gone, left + later, left + later), Range / 187, .001, "A card was dropped too early");
    }
    QVector<RangeStart> gone;
    card(gone, "a", Day, left, 187, now);
    require(at(gone, now, now) == 0., "A card that left is still counted");
    near(at(gone, now, left - 60), Range / 187, .001, "Leaving changed the past");
    card(gone, "b", Day, now, 289, now);
    near(at(gone, now, now), Range / 289, .001, "The other card must stay alone");
    near(at(gone, now, left - 60), Range / 187 + Range / 289, .001, "Both cards worked before");
    // One of two cards of an identity leaves: after an hour the other one is read alone.
    QVector<RangeStart> half;
    card(half, "a", Day, now, 200, now);
    card(half, "a", Day + 90, now - 4000, 200, now);
    near(at(half, now, now), Range / 200, .02, "One card of two must be read alone an hour later");
    near(at(half, now, now - 4300), 2 * Range / 200, .02, "Both cards must be read before");

    // Back after a silence: its own speed at once, 0 during the silence, never the silence in the average.
    for (const qint64 silence : {1500, 5400, 11212}) {
        QVector<RangeStart> back;
        card(back, "a", Day, Day + 5600, 187, now);
        const qint64 stop = back.last().issued, again = stop + silence;
        card(back, "a", again, now, 187, now);
        near(at(back, now, stop + 100), Range / 187, .001, "Before the silence");
        require(at(back, now, again - 60) == 0., "The silence is not work");
        near(at(back, now, again), Range / 187, .001, "A card that comes back keeps its speed");
        near(at(back, now, again + 1800), Range / 187, .001, "The silence entered the average");
        QVector<RangeStart> first = back;
        while (first.last().issued > again) first.removeLast();
        first.last().finished = false;
        near(at(first, again + 30, again + 30), Range / 187, .001, "The first ticket back must read the known speed");
    }

    // A long wait without any block changes nothing: the starts go on, and no block enters the reading.
    // The list could not be read for an hour: the last reading holds at its own time, never 0.
    near(at(steady, now, now + 3600), Range / 187, .001, "A time after the last reading must be the last reading");
    // Before the first ticket known: no reading. Before anybody worked on a chain known whole: 0.
    require(!at(steady, now, Day - 60, Day), "A time before the list was read as a speed");
    require(at(steady, now, Day - 60, 0) == 0., "Nobody worked before the first ticket");

    // Hours that go back: blocks out of order, a clock behind the tickets, tickets in any order.
    const auto back = workingPower(steady, 0, now, {now - 100, now - 900, now - 500});
    for (const auto& value : back) near(value, Range / 187, .001, "The order of the times asked changed the answer");
    near(at(steady, now - 150, now - 150), Range / 187, .001, "A clock behind the tickets lost the card");
    auto turned = steady;
    std::reverse(turned.begin(), turned.end());
    require(workingPower(turned, 0, now, {now, now - 5000}) == workingPower(steady, 0, now, {now, now - 5000}),
            "The order of the list changed the answer");

    // The chain before the update: ranges of another length, reserved one hour. Each counts for its own length.
    QVector<RangeStart> older;
    for (qint64 start = Day - 100000; start < Day; start += 748) older.append({"a", start, 4 * Range, true});
    card(older, "a", older.last().issued + 748, now, 187, now);
    for (qint64 time = Day - 90000; time <= now; time += 997) near(at(older, now, time), Range / 187, .001, "The length of the ranges entered the speed");
}

struct Spread { double least{1e300}, most{}, mean{}, deviation{}; };
Spread spread(const std::vector<double>& values)
{
    Spread out;
    for (const double v : values) out.least = std::min(out.least, v), out.most = std::max(out.most, v), out.mean += v / double(values.size());
    for (const double v : values) out.deviation += (v - out.mean) * (v - out.mean) / double(values.size());
    out.deviation = std::sqrt(out.deviation);
    return out;
}
void say(const char* name, const Spread& s)
{
    std::cout << name << ": min " << s.least / 1e12 << " T, max " << s.most / 1e12 << " T, mean " << s.mean / 1e12 << " T, deviation "
              << 100. * s.deviation / s.mean << " %\n";
}

// tickets-reels.json: {"blocs": [[height, time]], "rap": [[height, block time, range, miner, deadline, card, request]]}
void replay(const QString& path)
{
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "The real tickets cannot be read");
    const auto data = QJsonDocument::fromJson(file.readAll()).object();
    QVector<RangeStart> starts;
    QHash<qint64, int> settled;
    QVector<qint64> blocks;
    for (const auto& value : data["blocs"].toArray()) blocks.append(value.toArray()[1].toInteger());
    for (const auto& value : data["rap"].toArray()) {
        const auto row = value.toArray();
        starts.append({row[3].toString(), row[4].toInteger() - 3600, Range, true});
        ++settled[row[1].toInteger()];
    }
    std::sort(starts.begin(), starts.end(), [](const auto& a, const auto& b) { return a.issued < b.issued; });
    const auto clock = [](int h, int m) { return QDateTime(QDate(2026, 12, 23), QTime(h, m), QTimeZone("Europe/Paris")).toSecsSinceEpoch(); };
    const qint64 from = clock(0, 50), to = clock(10, 50), last = starts.last().issued;
    std::vector<double> before, live, graph;
    QJsonArray curve;
    for (qint64 time = from; time < to; time += 300) {
        double shown = 0.;
        for (const auto block : blocks)
            if (block > time - 600 && block <= time) shown += settled[block] * Range / 600.;
        before.push_back(shown);
        // Live: only what a node knew then. A range is finished once its miner started another one.
        QVector<RangeStart> known;
        QHash<QString, qsizetype> open;
        for (const auto& start : starts) {
            if (start.issued > time) break;
            if (open.contains(start.miner)) known[open[start.miner]].finished = true;
            open[start.miner] = known.size();
            known.append(start);
            known.last().finished = false;
        }
        const auto now = at(known, time, time), later = at(starts, last, time);
        require(now && later, "The night has no hole");
        live.push_back(*now);
        graph.push_back(*later);
        curve.append(QJsonArray{time, shown, *now, *later});
    }
    std::cout.precision(4);
    say("shown until now (blocks of ten minutes)", spread(before));
    say("cards at work, read live", spread(live));
    say("cards at work, on the graph afterwards", spread(graph));
    // The third miner tried eight ranges just before 5 o'clock.
    const auto calm = std::size_t((clock(6, 0) - from) / 300);
    say("two miners only, from 6:00, blocks", spread({before.begin() + calm, before.end()}));
    say("two miners only, from 6:00, live", spread({live.begin() + calm, live.end()}));
    if (qEnvironmentVariableIsSet("PGN_POWER_CURVE")) {
        QFile out(qEnvironmentVariable("PGN_POWER_CURVE"));
        require(out.open(QIODevice::WriteOnly), "The curve cannot be written");
        out.write(QJsonDocument(curve).toJson(QJsonDocument::Compact));
    }
}
}

int main(int argc, char** argv)
{
    try {
        cases();
        if (argc > 1) replay(QString::fromLocal8Bit(argv[1]));
        std::cout << "network power ok\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << "\n";
        return 1;
    }
}
