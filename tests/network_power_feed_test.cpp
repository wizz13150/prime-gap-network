// The list of tickets, read page by page as a node gives it: the power of the cards at work comes from it and nothing else.
#include "ui/network_power_feed.h"
#include <QCoreApplication>
#include <QTemporaryDir>
#include <QThread>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>

using namespace pgn::ui;
namespace {
const QString Genesis(64, 'a');
constexpr qint64 Day = 1798200000;
constexpr double Range = 250e12;
void require(bool ok, const std::string& what)
{
    if (!ok) throw std::runtime_error(what);
}

// A node: tickets under way first, then the settled ones, the newest block first; 100 a page.
struct Node {
    struct Ticket { QString request, miner; qint64 issued{}, done{}; qint64 height{}; bool dropped{}; };
    QVector<Ticket> tickets;
    qint64 now{}, height{};
    int asked{}, deepest{};
    bool ready{true}, fails{}, partial{};

    void mine(const QString& miner, qint64 from, qint64 to, qint64 each)
    {
        for (qint64 at = from; at < to; at += each)
            tickets.append({QString("%1").arg(tickets.size() + 1, 64, 16, QChar('0')).right(16) + QString(48, 'e'), miner, at, at + each, 0, false});
    }
    // A block every ten minutes settles what was handed in before it.
    void advance(qint64 to, qint64 every = 600)
    {
        for (; now + every <= to; ) {
            now += every;
            ++height;
            for (auto& ticket : tickets)
                if (!ticket.height && !ticket.dropped && ticket.done <= now - 60) ticket.height = height;
        }
        now = to;
    }
    QJsonObject page(int offset)
    {
        ++asked;
        deepest = std::max(deepest, offset);
        QVector<const Ticket*> live, settled;
        for (const auto& ticket : tickets) {
            if (ticket.issued > now || (ticket.height && ticket.height > height)) continue;
            if (ticket.height) settled.append(&ticket);
            else if (!ticket.dropped || ticket.issued + 7200 > now) live.append(&ticket);
        }
        std::stable_sort(live.begin(), live.end(), [](auto* a, auto* b) { return a->issued > b->issued; });
        std::stable_sort(settled.begin(), settled.end(), [](auto* a, auto* b) { return a->height > b->height; });
        const auto all = live + settled;
        QJsonArray leases;
        for (qsizetype i = offset; i < std::min<qsizetype>(all.size(), offset + 100); ++i) {
            const auto& t = *all[i];
            QJsonObject lease{{"request", t.request}, {"miner_script", t.miner}, {"issued_time", t.issued},
                              {"start", "150000000000000000000"}, {"end", "150000250000000000000"}};
            if (t.height) lease.insert("settlement_height", t.height), lease.insert("report_root", QString(64, 'f'));
            else lease.insert("source", "gateway_pending");
            if (!t.height && !t.dropped && t.done <= now) lease.insert("report_root", QString(64, 'f'));
            leases.append(lease);
        }
        QJsonObject out{{"genesis", Genesis}, {"height", height}, {"bestblockhash", QString(64, 'b')}, {"leases", leases}};
        if (partial && live.size() > 100 && offset == 0) out.insert("ticket_count_minimum", 100);
        else out.insert("active_lease_count", qint64(all.size()));
        return out;
    }
};

std::unique_ptr<NetworkPowerFeed> feedOf(Node& node)
{
    auto feed = std::make_unique<NetworkPowerFeed>(Genesis, QString());
    feed->clock = [&node] { return node.now; };
    feed->readPage = [&node](int offset, NetworkPowerFeed::Reply done) {
        if (!node.ready) return false;
        if (node.fails) done({}, "Work changed");
        else done(node.page(offset), {});
        return true;
    };
    return feed;
}
void near(std::optional<double> value, double wanted, double part, const std::string& what)
{
    require(value && std::abs(*value / wanted - 1.) <= part, what + ": " + networkPowerText(value).toStdString());
}

void reading()
{
    Node node;
    node.now = Day;
    node.mine("one", Day + 10, Day + 3 * 86400, 187);
    node.mine("two", Day + 20, Day + 3 * 86400, 289);
    const double both = Range / 187 + Range / 289;
    node.advance(Day + 86400);
    auto feed = feedOf(node);
    require(!feed->now(), "Something was said before any reading");
    node.ready = false;
    feed->step();
    require(!feed->now(), "A node that is not there gave a reading");
    node.ready = true;
    node.fails = true;
    feed->step();
    require(!feed->now(), "A refused page gave a reading");
    node.fails = false;
    feed->step();
    near(feed->now(), both, .01, "The first page must be enough for the power now");
    require(!feed->at({Day + 3600}).front(), "A time that was not read must have no reading");
    // The rest comes one page at a time, to the first ticket.
    int steps = 0;
    while (feed->since() > 0 && steps < 40) node.advance(node.now + 5), feed->step(), ++steps;
    require(feed->since() == 0 && steps <= 14, "The whole list must come within a page every step: " + std::to_string(steps));
    std::vector<qint64> times;
    for (qint64 at = Day + 7200; at <= node.now; at += 300) times.push_back(at);
    for (const auto& value : feed->at(times)) near(value, both, .01, "The past must be as steady as the cards");
    // Then only the first page, once a minute.
    const int before = node.asked;
    node.deepest = 0;
    for (int i = 0; i < 120; ++i) node.advance(node.now + 5), feed->step();
    require(node.asked - before <= 11 && node.deepest == 0, "A known list was walked again");

    // No block for five hours: the cards go on, and so does the reading.
    for (int i = 0; i < 300; ++i) {
        node.advance(node.now + 60, 1 << 30);
        feed->step();
        if (const auto value = feed->now()) near(value, both, .01, "A long wait for a block changed the power");
        else throw std::runtime_error("A long wait for a block lost the reading");
    }
    // The node goes away: the last reading holds three minutes, then nothing is said, never 0.
    node.ready = false;
    node.now += 150;
    feed->step();
    near(feed->now(), both, .01, "A short silence of the node");
    node.now += 60;
    feed->step();
    require(!feed->now(), "An old reading was shown as the power now");
    node.ready = true;
    node.advance(node.now + 600);
    for (int i = 0; i < 5; ++i) feed->step();
    near(feed->now(), both, .01, "The node came back");

    // Closed for a day, then opened again: only what is new is walked.
    const auto kept = feed->kept();
    node.advance(node.now + 20 * 3600);
    auto again = feedOf(node);
    again->restore(QJsonDocument::fromJson(QJsonDocument(kept).toJson()).object());
    require(again->known() && !again->now(), "What was kept is known, but it is not the power now");
    node.asked = 0;
    for (int i = 0; i < 14; ++i) again->step();
    near(again->now(), both, .01, "Opened again");
    require(again->since() == 0 && node.asked <= 9, "The whole list was walked again: " + std::to_string(node.asked) + " pages, known from " + std::to_string(again->since()));
    times.clear();
    for (qint64 at = Day + 7200; at <= node.now; at += 600) times.push_back(at);
    for (const auto& value : again->at(times)) near(value, both, .01, "The hours it was closed must have no hole");
    auto other = std::make_unique<NetworkPowerFeed>(QString(64, 'b'), QString());
    other->restore(kept);
    require(!other->known(), "Another chain's tickets were taken");
    // The chain goes back a few blocks: the same tickets stay the same.
    node.height -= 4;
    for (auto& ticket : node.tickets)
        if (ticket.height > node.height) ticket.height = 0;
    for (int i = 0; i < 4; ++i) node.now += 61, again->step();
    near(again->now(), both, .01, "The chain went back");
}

// The number is worked out for a new list or a new minute, and never at every step for nothing.
void quiet()
{
    Node node;
    node.now = Day;
    node.mine("one", Day + 10, Day + 86400, 187);
    node.advance(Day + 7200);
    auto feed = feedOf(node);
    for (int i = 0; i < 20; ++i) node.now += 5, feed->step();
    node.ready = false;  // no new list from here
    node.now += 60 - node.now % 60;
    feed->step();
    int told = 0;
    feed->changed = [&] { ++told; };
    const auto revision = feed->revision();
    for (int i = 0; i < 11; ++i) node.now += 5, feed->step();
    require(told == 0 && feed->revision() == revision, "The power was told again within its minute");
    node.now += 5;
    feed->step();
    require(told == 1, "A new minute must tell the power");
    node.ready = true;
    node.now += 5;
    feed->step();
    require(told == 2 && feed->revision() != revision, "A new list must tell the power at once");
    // What is kept in memory is the same answer, and never the one of an older list.
    const std::vector<qint64> times{node.now - 600, node.now - 60, node.now};
    const auto first = feed->at(times), second = feed->at(times);
    auto fresh = feedOf(node);
    fresh->restore(feed->kept());
    require(first == second && first == fresh->at(times), "The same times gave another answer");
}

// Twenty-five days: the first ticket stays on the graph, whatever its age and however long the application was closed.
void wholeChain()
{
    Node node;
    node.now = Day;
    const auto end = Day + 25 * 86400;
    node.mine("one", Day + 10, end, 187);
    node.advance(Day + 12 * 86400);
    auto feed = feedOf(node);
    for (int i = 0; i < 90; ++i) node.advance(node.now + 5), feed->step();
    const auto whole = [&](NetworkPowerFeed& read, const std::string& what) {
        require(read.since() == 0 && read.first() == Day + 10, what + ": the first ticket is gone");
        std::vector<qint64> times;
        for (qint64 at = Day + 3600; at <= node.now; at += 3600) times.push_back(at);
        for (const auto& value : read.at(times)) near(value, Range / 187, .01, what);
    };
    whole(*feed, "Older than a week");
    // Twelve days closed are more than the pages it may take to join: the past is read again, none of it is lost.
    const auto kept = feed->kept();
    node.advance(end - 7200);
    auto again = feedOf(node);
    again->restore(QJsonDocument::fromJson(QJsonDocument(kept).toJson()).object());
    for (int i = 0; i < 200; ++i) {
        node.advance(node.now + 5), again->step();
        require(again->first() == Day + 10 && again->since() == 0, "The past left the graph while the new pages were read");
    }
    whole(*again, "Closed for twelve days");
    node.asked = 0;
    for (int i = 0; i < 120; ++i) node.advance(node.now + 5), again->step();
    require(node.asked <= 11, "A chain read to its first ticket was walked again");

    // Tickets kept here that the node no longer lists never stop the reading before the first ticket.
    Node fresh;
    fresh.now = Day;
    fresh.mine("one", Day + 10, end, 187);
    fresh.advance(Day + 12 * 86400);
    auto part = feedOf(fresh);
    for (int i = 0; i < 3; ++i) fresh.advance(fresh.now + 5), part->step();
    require(part->since() > 0, "The first pages read the whole list");
    auto stale = part->kept();
    auto rows = stale.value("starts").toArray();
    for (int i = 0; i < 300; ++i) rows.append(QJsonArray{QString("%1").arg(i, 16, 16, QChar('a')), "one", Day + 6 * 86400, Range, true});
    stale.insert("starts", rows);
    auto read = feedOf(fresh);
    read->restore(stale);
    for (int i = 0; i < 200 && read->since() > 0; ++i) fresh.advance(fresh.now + 5), read->step();
    require(read->since() == 0 && read->first() == Day + 10, "Tickets no longer listed stopped the reading before the first one");
}

void crowd()
{
    // Sixty miners with four cards: hundreds of tickets under way before the first settled one.
    Node node;
    node.now = Day;
    double all = 0.;
    for (int miner = 0; miner < 60; ++miner)
        for (int k = 0; k < 4; ++k) {
            const int each = 400 + 13 * miner + k;
            node.mine("m" + QString::number(miner), Day + 5 * miner + k, Day + 86400, each);
            all += Range / each;
        }
    node.partial = true;
    node.advance(Day + 7 * 3600);
    auto feed = feedOf(node);
    for (int i = 0; i < 12; ++i) node.advance(node.now + 5), feed->step();
    near(feed->now(), all, .03, "Every ticket under way must be read before the power is told");
    // A miner leaves without handing in its last tickets.
    for (auto& ticket : node.tickets)
        if (ticket.miner == "m0" && ticket.done > node.now) ticket.dropped = true;
    const auto stop = node.now;
    double without = all;
    for (int k = 0; k < 4; ++k) without -= Range / (400 + k);
    for (int i = 0; i < 2 * 720; ++i) node.advance(node.now + 5), feed->step();
    near(feed->now(), without, .03, "A miner that left is still counted");
    require(node.now - stop == 7200, "Two hours passed");
}

void kept()
{
    QTemporaryDir folder;
    Node node;
    node.now = Day;
    node.mine("one", Day + 10, Day + 86400, 187);
    node.advance(Day + 7200);
    const auto path = folder.filePath("runtime/network-power.json");
    {
        NetworkPowerFeed feed(Genesis, path);
        feed.clock = [&node] { return node.now; };
        feed.observe(node.page(0));
        near(feed.now(), Range / 187, .01, "The page tab 02 reads is enough");
        QThreadPool::globalInstance()->waitForDone();
    }
    NetworkPowerFeed feed(Genesis, path);
    feed.clock = [&node] { return node.now; };
    feed.start();
    for (int i = 0; i < 200 && !feed.known(); ++i) QThread::msleep(5), QCoreApplication::processEvents();
    near(feed.now(), Range / 187, .01, "The file gives back what was read");
    // A clock an hour behind the network: the newest ticket says the time.
    node.now -= 3600;
    near(feed.now(), Range / 187, .01, "A clock behind the network lost the cards");
    require(networkPowerText(2.195e12) == QString::fromUtf8("≈ 2.2 Tpos/s") && networkPowerText({}) == "no reading" && networkPowerText(0.) == "0 pos/s",
            "The number is not written as the panel writes it");
}
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    try {
        reading();
        quiet();
        wholeChain();
        crowd();
        kept();
        std::cout << "network power feed ok\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << "\n";
        return 1;
    }
}
