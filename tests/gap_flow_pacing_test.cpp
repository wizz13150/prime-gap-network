// Alex, 18 Dec: the points leave the card in groups instead of one by one at
// the engine's real rate (2 or 3 a second). This replays the real delivery
// chain into the real GapFlowModel and counts the departures per second.
//
// Delivery chain, as it runs since aaf77b4 and b7781a0a:
//  - the engine finds about 2.5 gaps a second (Poisson, fixed seed);
//  - it hands them over in packets: its display snapshot (engine-status.json,
//    live_finds) every second, or only the index every five seconds;
//  - horizon_status_stream.py prints a frame every second, unsynchronised
//    with the engine, newest find first in scopes.ticket.recent (30 rows) and
//    the best rows in record_pairs (100 rows).
// Built against the old model (lot-134) it fails: each packet leaves in
// 24 ms steps. Built against the paced model it must pass.
#include "ui/gap_flow_model.h"
#include <QJsonArray>
#include <QJsonObject>
#include <QHash>
#include <QString>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

using namespace pgn::ui;
namespace {
int failures = 0;
void require(bool yes, const char* message) {
    if (!yes) {
        ++failures;
        std::printf("ECHEC : %s\n", message);
    }
}

struct Find {
    qint64 at;
    QJsonObject row;
};

// Deterministic generator, the same on every toolchain.
struct Replay {
    std::uint64_t state;
    double uniform() {
        state = state * 6364136223846793005ULL + 1442695040888963407ULL;
        return (double((state >> 11) + 1)) / 9007199254740993.0;
    }
};

std::vector<Find> engineFinds(qint64 durationMs, double perSecond, std::uint64_t seed) {
    Replay random{seed};
    std::vector<Find> finds;
    double at = 0;
    qint64 sequence = 0;
    for (;;) {
        at += -std::log(random.uniform()) * 1000. / perSecond;
        if (at >= durationMs) break;
        const int gap = 900 + 2 * int(random.uniform() * 200);
        // Lower primes grow with the frontier, like the ticket search.
        const auto lower = QStringLiteral("15000000000") + QString::number(100000000000LL + qint64(at) * 1000 + 2 * ++sequence + 1);
        finds.push_back({qint64(at),
                         QJsonObject{{"lower_prime", lower},
                                     {"gap", gap},
                                     {"merit", QString::number(gap / 46.44, 'g', 16)}}});
    }
    return finds;
}

QJsonObject streamFrame(const std::vector<Find>& finds, qint64 snapshotAt) {
    QJsonArray recent, best;
    std::vector<const Find*> known;
    for (const auto& find : finds)
        if (find.at <= snapshotAt) known.push_back(&find);
    for (auto it = known.rbegin(); it != known.rend() && recent.size() < 30; ++it) recent.append((*it)->row);
    std::sort(known.begin(), known.end(), [](const Find* a, const Find* b) {
        return a->row.value("gap").toInt() > b->row.value("gap").toInt();
    });
    for (const auto* find : known) {
        if (best.size() >= 100) break;
        best.append(find->row);
    }
    return {{"schema", "PGN_HORIZON_MINING_VIEW_V1"},
            {"ticket_id", QString(64, 'c')},
            {"phase", "Searching"},
            {"work_role", "search"},
            {"target_merit", 28.5},
            {"speed_rate", 3.1e12},
            {"record_pairs", best},
            {"scopes", QJsonObject{{"ticket", QJsonObject{{"recent", recent}, {"best", best}}}}}};
}

struct Measure {
    int finds{}, departures{}, groups{}, peakPerSecond{}, peakFound{};
    qint64 closest{1 << 30}, latestDelay{}, totalDelay{};
    bool ordered{true};
    std::vector<int> perSecond;
};

Measure replay(qint64 snapshotMs, const std::vector<Find>& finds, qint64 durationMs) {
    GapFlowModel model;
    QHash<QString, qint64> born, deliveredAt;
    QHash<QString, qint64> foundAt;
    for (const auto& find : finds)
        foundAt.insert(find.row.value("lower_prime").toString() + ":" + QString::number(find.row.value("gap").toInt()), find.at);
    // The stream and the engine are not synchronised.
    for (qint64 frameAt = 370; frameAt < durationMs; frameAt += 1000) {
        const qint64 snapshotAt = frameAt / snapshotMs * snapshotMs;
        model.observe(streamFrame(finds, snapshotAt), "GPU-replay", frameAt);
        for (const auto& event : model.events())
            if (!born.contains(event.pair)) {
                born.insert(event.pair, event.born);
                deliveredAt.insert(event.pair, frameAt);
            }
    }
    Measure m;
    const qint64 lastSnapshot = (durationMs - 630) / snapshotMs * snapshotMs;
    for (const auto& find : finds)
        if (find.at <= lastSnapshot) ++m.finds;
    m.departures = born.size();
    std::vector<std::pair<qint64, qint64>> order;  // found, born
    for (auto it = born.cbegin(); it != born.cend(); ++it) order.push_back({foundAt.value(it.key()), it.value()});
    std::sort(order.begin(), order.end());
    std::vector<qint64> starts;
    for (std::size_t i = 0; i < order.size(); ++i) {
        starts.push_back(order[i].second);
        if (i > 0) {
            const qint64 gap = order[i].second - order[i - 1].second;
            if (gap < 0) m.ordered = false;
            m.closest = std::min(m.closest, gap);
            // Two points leaving less than 100 ms apart read as one group.
            if (gap < 100) ++m.groups;
        }
    }
    for (auto it = born.cbegin(); it != born.cend(); ++it) {
        const qint64 delay = it.value() - deliveredAt.value(it.key());
        m.latestDelay = std::max(m.latestDelay, delay);
        m.totalDelay += delay;
    }
    std::sort(starts.begin(), starts.end());
    for (std::size_t i = 0, j = 0; i < starts.size(); ++i) {
        while (starts[j] <= starts[i] - 1000) ++j;
        m.peakPerSecond = std::max<int>(m.peakPerSecond, int(i - j + 1));
    }
    std::vector<qint64> found;
    for (const auto& find : finds) found.push_back(find.at);
    for (std::size_t i = 0, j = 0; i < found.size(); ++i) {
        while (found[j] <= found[i] - 1000) ++j;
        m.peakFound = std::max<int>(m.peakFound, int(i - j + 1));
    }
    m.perSecond.assign(std::size_t(durationMs / 1000 + 6), 0);
    for (const auto start : starts)
        if (start >= 0 && start / 1000 < qint64(m.perSecond.size())) ++m.perSecond[std::size_t(start / 1000)];
    return m;
}

void report(const char* name, const Measure& m) {
    std::printf("%s : %d decouvertes livrees, %d departs, %d departs a moins de 100 ms du precedent (groupes),"
                " ecart minimal %lld ms, pic %d departs en 1 s (pic reel des decouvertes %d en 1 s),"
                " retard moyen %lld ms apres la trame, retard maximal %lld ms\n",
                name, m.finds, m.departures, m.groups, (long long)m.closest, m.peakPerSecond, m.peakFound,
                (long long)(m.departures ? m.totalDelay / m.departures : 0), (long long)m.latestDelay);
    std::printf("  departs par seconde, secondes 20 a 40 :");
    for (std::size_t s = 20; s < 40 && s < m.perSecond.size(); ++s) std::printf(" %d", m.perSecond[s]);
    std::printf("\n");
}
}  // namespace

int main() {
    const qint64 duration = 180000;
    const auto finds = engineFinds(duration, 2.5, 20261218);
    for (const auto& [name, snapshotMs] : {std::pair<const char*, qint64>{"snapshot 1 s (live_finds, b7781a0a)", 1000},
                                           std::pair<const char*, qint64>{"index 5 s (aaf77b4)", 5000}}) {
        const auto m = replay(snapshotMs, finds, duration);
        report(name, m);
        require(m.departures == m.finds, "a delivered find never left the card, or one left twice");
        require(m.ordered, "a later find left before an earlier one");
        require(m.groups == 0, "points leave in groups: two departures less than 100 ms apart");
        require(m.peakPerSecond <= 8, "more than 8 departures in one second while the engine finds about 2.5");
        require(m.latestDelay <= 5000, "a point left more than five seconds after its frame");
    }
    // A packet arriving before the previous one has left keeps the order,
    // without a group, and ends within five seconds (R28 overlapping bursts).
    GapFlowModel overlap;
    std::vector<Find> early;
    for (int i = 0; i < 6; ++i) early.push_back({i * 10, QJsonObject{{"lower_prime", QStringLiteral("150000000000") + QString::number(200001 + 10000 * i)},
                                                                     {"gap", 1000 + 2 * i},
                                                                     {"merit", QString::number((1000 + 2 * i) / 46.44, 'g', 16)}}});
    overlap.observe(streamFrame(early, -1), "GPU", 0);
    overlap.observe(streamFrame(early, 25), "GPU", 10);
    overlap.observe(streamFrame(early, 60), "GPU", 20);
    std::vector<qint64> starts;
    for (const auto& event : overlap.events()) starts.push_back(event.born);
    require(starts.size() == 6 && std::is_sorted(starts.begin(), starts.end()), "overlapping packets reordered the finds");
    require(!starts.empty() && starts.back() <= 20 + 5000, "overlapping packets were pushed beyond five seconds");
    for (std::size_t i = 1; i < starts.size(); ++i)
        require(starts[i] - starts[i - 1] >= 50, "overlapping packets left as a group");
    std::printf("%s (%d echec(s))\n", failures ? "ECHEC" : "OK", failures);
    return failures ? 1 : 0;
}
