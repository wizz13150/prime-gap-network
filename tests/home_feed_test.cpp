#include "app/home_feed.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QStringListModel>
#include <QTemporaryDir>
#include <cmath>
#include <iostream>
#include <stdexcept>

// Home reads the ledger of the chain and the state of this computer. Nothing it shows is invented: what is not known is absent.
namespace {
using pgn::app::HomeFeed;
using pgn::ui::HomeLedger;

void check(bool value, const char* message)
{
    if (!value) throw std::runtime_error(message);
}
bool wait(const std::function<bool()>& ready)
{
    QElapsedTimer clock;
    clock.start();
    while (!ready() && clock.elapsed() < 5000) QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    return ready();
}

const QString me = "0014" + QString(40, 'a'), other = "0014" + QString(40, 'b');

void run(sqlite3* base, const QString& sql)
{
    char* problem{};
    if (sqlite3_exec(base, sql.toUtf8().constData(), nullptr, nullptr, &problem) != SQLITE_OK) throw std::runtime_error(problem);
}

QString coins(qint64 value) { return QString::number(value * pgn::wallet::AtomicUnitsPerCoin); }

// Three blocks: one of the 24 hours before, two of the last 24 hours. The tables are those of reward_store.h.
void ledger(const QString& file, qint64 midnight, int blocks)
{
    sqlite3* base{};
    check(sqlite3_open(file.toUtf8().constData(), &base) == SQLITE_OK, "ledger opened");
    QFile store(QStringLiteral(PGN_SOURCE_DIR "/src/ui/reward_store.h"));
    check(store.open(QIODevice::ReadOnly), "ledger schema");
    const auto text = QString::fromUtf8(store.readAll());
    static const QRegularExpression table("\"(CREATE TABLE IF NOT EXISTS (?:block|award|total|report|audited|summary)\\([^\"]+)\"");
    for (auto it = table.globalMatch(text); it.hasNext();) run(base, it.next().captured(1));
    const auto insert = [&](const QString& name, const QMap<QString, QString>& values) {
        // Every column of the real table, filled with what the test does not care about.
        sqlite3_stmt* info{};
        sqlite3_prepare_v2(base, ("PRAGMA table_info(" + name + ")").toUtf8().constData(), -1, &info, nullptr);
        QStringList columns, cells;
        while (sqlite3_step(info) == SQLITE_ROW) {
            const auto column = QString::fromUtf8(reinterpret_cast<const char*>(sqlite3_column_text(info, 1)));
            const bool words = QByteArray(reinterpret_cast<const char*>(sqlite3_column_text(info, 2))) == "TEXT";
            columns << '"' + column + '"';
            cells << values.value(column, words ? "''" : "0");
        }
        sqlite3_finalize(info);
        run(base, "INSERT INTO " + name + "(" + columns.join(',') + ") VALUES(" + cells.join(',') + ")");
    };
    const qint64 times[]{midnight - 80000, midnight + 600, midnight + 4200};
    for (int height = 1; height <= blocks; ++height) {
        const auto h = QString::number(height), time = QString::number(times[height - 1]);
        const auto owner = height == 2 ? other : me;
        insert("block", {{"height", h}, {"hash", "'" + QString(64, QChar('0' + height)) + "'"}, {"time", time}, {"target", QString::number(28 * 65536)}});
        insert("award", {{"height", h}, {"time", time}, {"kind", "0"}, {"grp", "0"}, {"coin", coins(17)}, {"owner", "'" + owner + "'"},
            {"gap", QString::number(1300 + height * 2)}, {"merit", QString::number(28 + height)}, {"ticket_number", "'" + h + "'"}, {"lower", "'101'"}});
        insert("summary", {{"height", h}, {"owner", "'" + owner + "'"}, {"gap", QString::number(1300 + height * 2)}, {"merit", QString::number(28 + height)}, {"coin", coins(18)}});
        for (int i = 0; i < height; ++i) {
            const auto request = QString("'r%1-%2'").arg(height).arg(i);
            insert("report", {{"request", request}, {"ticket_request", "'t" + h + "-" + QString::number(i) + "'"}, {"height", h}, {"owner", "'" + owner + "'"}, {"ticket_number", "'" + QString::number(height * 10 + i) + "'"},
                {"target_height", h}, {"target", QString::number(i == 1 ? 27 * 65536 : 0)}});
        }
    }
    sqlite3_close(base);
}
}

int main(int argc, char** argv)
try {
    QCoreApplication app(argc, argv);
    QTemporaryDir folder;
    // The feed reads the clock of the computer: the day of the test begins two hours before the hour under way.
    const auto now = QDateTime::currentSecsSinceEpoch() / 3600 * 3600, midnight = now - 7200;
    const auto file = folder.filePath("rewards.sqlite");
    ledger(file, midnight, 3);

    HomeLedger reader;
    const HomeLedger::Ask question{file, {me}, {me}, {{me, "Wizz"}, {other, "Nova"}}, now};
    const auto chain = reader.read(question);
    check(chain.value("height") == 3 && chain.value("difficulty").toDouble() == 28, "tip and difficulty");
    const auto spans = chain.value("spans").toArray();
    check(spans.size() == 3, "the last 24 hours, the 24 before, all days");
    const auto span = [&](int i) { return spans.at(i).toObject(); };
    check(span(0).value("ranges") == 5 && span(1).value("ranges") == 1 && span(2).value("ranges") == 6, "tickets of each period");
    check(span(0).value("blocks") == 2 && span(2).value("blocks") == 3, "blocks of each period");
    check(span(0).value("mine") == 3 && span(2).value("mine") == 4, "the tickets of this person");
    check(span(0).value("earned") == 1700 && span(2).value("issued") == 5400, "amounts in hundredths of a coin");
    check(span(0).value("miners") == 2 && span(1).value("miners") == 1, "miners of each period");
    {   // Two computers of one person: one miner in the count and in the ranking, under the address that mined the most.
        const auto both = reader.read({file, {other, me}, {me}, {{me, "Wizz"}, {other, "Wizz"}}, now});
        const auto ranks = both.value("ranks").toArray();
        check(both.value("spans").toArray().at(0).toObject().value("miners") == 1, "two computers of one person counted as two miners");
        check(ranks.size() == 1 && ranks.at(0).toObject().value("ranges") == 6 && ranks.at(0).toObject().value("golds") == 3, "two computers of one person on two lines of the ranking");
    }
    check(reader.read(question) == chain, "an identical reading");
    // Alex, 26 Dec 2026: at midnight UTC the page was empty. Its window slides hour by hour instead.
    const auto hours = [&](int i) { return span(i).value("hours").toArray(); };
    check(chain.value("from").toInteger() == midnight - 75600 && hours(0).at(21) == 2 && hours(0).at(22) == 3 && hours(1).at(22) == 1, "each window from its first hour");
    check(span(0).value("found").toArray() == QJsonArray{1, 0, 0, 0} && span(2).value("found").toArray() == QJsonArray{2, 0, 0, 0}, "what this person found, by rosette");
    check(hours(2).at(int(midnight / 3600 % 24)) == 2 && hours(2).at(int((midnight / 3600 + 1) % 24)) == 4, "all days by hour of the day");
    auto justAfter = question;
    justAfter.now = midnight + 60;
    check(reader.read(justAfter).value("spans").toArray().at(0).toObject().value("ranges") == 6, "midnight empties nothing");
    check(reader.read(question) == chain, "the older blocks are counted once");
    {   // A reward joins the balance at the last block of its wait; the shorter wait counts from its date on, for all of them.
        const auto wide = folder.filePath("wait.sqlite");
        ledger(wide, midnight, 3);
        sqlite3* base{};
        sqlite3_open(wide.toUtf8().constData(), &base);
        run(base, "DELETE FROM award"); run(base, "DELETE FROM block"); run(base, "DELETE FROM summary"); run(base, "DELETE FROM report");
        const auto chain = [&](int gap) { for (int height = 1; height <= 150; ++height) {
            const auto h = QString::number(height);
            run(base, "INSERT INTO block(height,hash,time,target,gold,explained,problem) VALUES(" + h + ",'" + h + "'," + QString::number(now - (150 - height) * gap) + ",1835008,1,1,'')");
        } };
        chain(600);
        run(base, "INSERT INTO award(height,position,block,time,kind,grp,coin,owner,request,ticket_number,gap,lower,merit,claimed_at,pot,shares) SELECT height,0,hash,time,0,0," + coins(1) + ",'" + QString(me) + "','','1',1300,'101',28,0,0,0 FROM block");
        const auto moves = [&](int wait, qint64 since, int gap = 600) {
            QHash<qint64, qint64> at; // the height of a block, and what joins the balance there
            HomeLedger fresh;
            for (const auto& one : fresh.read({wide, {me}, {me}, {}, now, wait, since}).value("matured").toArray())
                at[150 - (now - one.toArray().at(0).toInteger()) / gap] = one.toArray().at(1).toInteger();
            return at;
        };
        const auto usual = moves(100, 0), shorter = moves(36, now - 25 * 600), old = moves(36, now - 300 * 86400);
        check(usual.size() == 50 && usual.value(101) == 100 && usual.value(150) == 100, "a hundred blocks before the balance");
        // The median time of block 130 is the time of block 125: the rewards of blocks 30 to 94 arrive there together.
        check(shorter.value(129) == 100 && shorter.value(130) == 6500 && shorter.value(131) == 100 && shorter.size() == 50, "the shorter wait frees what has waited enough");
        check(old.value(150) == 100 && old.value(37) == 100 && old.size() == 114, "a shorter wait since long ago");
        run(base, "DELETE FROM block");
        chain(1800); // 75 hours: the last 50 are told block by block, what is older hour by hour
        HomeLedger fresh;
        qint64 total = 0, exact = 0;
        for (const auto& one : fresh.read({wide, {me}, {me}, {}, now, 36, now - 300 * 86400}).value("matured").toArray()) {
            const auto age = now - one.toArray().at(0).toInteger(), amount = one.toArray().at(1).toInteger();
            total += amount;
            if (age <= 50 * 3600) exact += age % 1800 == 0 && amount == 100;
        }
        check(total == 11400 && exact == 101, "the balance curve goes back to the first reward");
        sqlite3_close(base);
    }
    check(HomeLedger::blockHash(file, 2) == QString(64, '2') && HomeLedger::blockHash(file, 9).isEmpty(), "the block of a height");
    const auto person = reader.identity(question);
    check(person.value("ranges") == 4 && person.value("golds") == 2 && person.value("rosettes") == 0 && person.value("blocks").toArray().size() == 2 && person.value("blocks").toArray().contains(1) && person.value("blocks").toArray().contains(3), "what one person found, all days");
    check(person.value("tickets").toArray() == QJsonArray{10, 30, 31, 32}, "the ranges one person mined, none of another's");
    check(reader.identity({file, {me, other}, {me}, {}, now}).value("tickets").toArray() == QJsonArray{10, 20, 21, 30, 31, 32}, "one person on two computers, each with its address: the ranges of both");
    const auto targets = person.value("targets").toArray();
    check(targets.size() == 6 && targets.contains(QJsonArray{31, 27 * 65536}) && targets.contains(QJsonArray{20, 28 * 65536}), "the target of every ticket: its own, or the one of its block");
    check(person.value("longest").toObject().value("gap") == 1306 && person.value("best").toObject().value("merit") == 31, "its largest gap and its best merit");
    check(reader.identity({file, {}, {}, {}, now}).isEmpty() && reader.identity({folder.filePath("absent.sqlite"), {me}, {me}, {}, now}).isEmpty(), "nobody, or no file: nothing is said");
    check(reader.read({folder.filePath("absent.sqlite"), {me}, {me}, {}, now}).isEmpty(), "no file, no figure");

    HomeFeed feed;
    feed.ask = [&] { return question; };
    int walletReads = 0, told = 0;
    feed.readWallet = [&] { ++walletReads; };
    feed.present = [&] { ++told; };
    feed.chain("Gold testnet");
    const auto at = QDateTime::fromSecsSinceEpoch(now, QTimeZone::utc());
    auto packet = feed.packet(at);
    check(!packet.contains("read") && !packet.contains("height") && !packet.contains("difficulty") && !packet.contains("notice")
        && !packet.contains("candidate") && !packet.value("wallet").toObject().contains("balance"), "unknown figures are absent");
    check(told == 0, "a hidden Home is told nothing");
    feed.show(true, false);
    check(wait([&] { return told > 0 && feed.packet(at).value("read") == true; }), "the ledger is read when Home opens");
    check(walletReads == 1 && feed.packet(at).value("height") == 3, "the wallet and the height");

    feed.head(QString(64, 'c'), 4, at.addSecs(-30), 8, "UP TO DATE");
    packet = feed.packet(at);
    check(packet.value("height") == 4 && packet.value("node").toObject().value("peers") == 8
        && packet.value("node").toObject().value("sync") == "Up to date", "a newer head than the ledger");
    const auto card = feed.summary(at);
    check(card.blockAge == 30, "age of the block");
    check(card.tickets == 5 && card.blocks == 2 && card.hours.size() == 24 && card.hours[21] == 2 && card.hours[22] == 3 && card.firstHour == int((midnight - 75600) / 3600 % 24)
        && card.gold.contains("merit 31.00") && card.gold.endsWith("Wizz") && !card.light, "the day in the tray card");

    const auto work = [](int ticket, const QString& phase, int gap, double merit) {
        return QJsonObject{{"phase", phase}, {"ticket_number", ticket}, {"target_merit", 28.}, {"work_role", phase == "Auditing" ? "audit" : "search"},
            {"scopes", QJsonObject{{"ticket", QJsonObject{{"best", gap ? QJsonArray{QJsonObject{{"gap", gap}, {"merit", merit}}} : QJsonArray{}}}}}}};
    };
    check(!feed.packet(at).value("node").toObject().contains("extra"), "no extra corpus kept here");
    feed.corpus("On");
    check(feed.packet(at).value("node").toObject().value("extra") == "On", "the extra corpus of this node");
    using Card = pgn::app::HomeFeed::Card;
    QVector<Card> cards{{"GPU-a", "RTX 3090", true, false, work(5253, "Searching", 1176, 25.3), 0.68, 100, {"Sent", "Sent"}},
        {"GPU-b", "Wizz · RTX 3060", true, false, work(5261, "Searching", 1290, 28.4), 0.2, 600, {}}};
    const auto cardRows = [&] { return feed.packet(at).value("mining").toObject().value("cards").toArray(); };
    feed.mining(cards, "GPU-b", false);
    auto one = cardRows().at(0).toObject(), other = cardRows().at(1).toObject();
    check(feed.packet(at).value("mining").toObject().value("running") == true && cardRows().size() == 2 && one.value("device") == "RTX 3090"
        && one.value("ticket") == "5253" && one.value("progress") == 0.68 && one.value("eta") == 100 && one.value("best") == 1176
        && one.value("audits").toArray().size() == 2 && other.value("tier") == "Gold", "every card this person manages");
    check(feed.summary(at).ticket == "5261" && feed.summary(at).progress == 0.2, "the chosen card, where there is room for one");
    cards[1].frame["sample_stale"] = true;
    feed.mining(cards, "GPU-b", false);
    check(feed.summary(at).ticket == "5261" && !feed.summary(at).progress && !cardRows().at(1).toObject().contains("progress"), "a measure of before is not told as the progress of now");
    cards[1].on = false;
    feed.mining(cards, "GPU-b", false);
    check(cardRows().at(1).toObject().value("progress") == 0.2, "a card at rest keeps its last progress");
    cards[1].on = true;
    // Alone and at rest, it stands for the mining asked here: what it measured before is not the progress of now.
    for (const bool late : {false, true}) {
        QVector<Card> alone{cards[1]};
        alone[0].on = alone[0].late = late;
        feed.mining(alone, "GPU-b", true);
        check(!cardRows().at(0).toObject().contains("progress"), "mining asked, nothing measured yet");
        feed.mining(alone, "GPU-b", false);
        check(cardRows().at(0).toObject().contains("progress"), "at rest, the last progress is known");
    }
    cards[1].frame = work(5261, "Auditing", 0, 0);
    feed.mining(cards, "GPU-b", false);
    check(cardRows().at(1).toObject().value("best") == 1290 && cardRows().at(1).toObject().value("tier") == "Gold", "the best gap stays while the audits run");
    cards[0].progress = 2, cards[0].eta = -1, cards[0].frame = work(5254, "Searching", 0, 0), cards[1].late = true;
    feed.mining(cards, "GPU-a", false);
    one = cardRows().at(0).toObject(), other = cardRows().at(1).toObject();
    check(!one.contains("best") && !one.contains("progress") && !one.contains("eta"), "the best gap of another ticket, an impossible progress");
    check(other.value("late") == true && other.value("running") == false && !other.contains("eta"), "a computer that went silent is not said to be mining");
    cards = QVector<Card>(6, cards[1]);
    cards[5] = {"GPU-f", "RTX 5090", true, false, work(5300, "Searching", 0, 0), 0.5, 100, {}};
    feed.mining(cards, "", false);
    check(cardRows().size() == 4 && cardRows().at(0).toObject().value("ticket") == "5300", "never more than four cards, those at work first");
    feed.mining({}, "", false);
    check(cardRows().isEmpty() && feed.packet(at).value("mining").toObject().value("running") == false && !feed.summary(at).mining, "no card at all");

    using namespace pgn::social::news;
    const auto row = [&](const QString& text, Link link, qint64 start) {
        Row one;
        one.content = {text, std::move(link), start * 1000, (start + 86400) * 1000};
        return one;
    };
    feed.setNews({row("Beta 149 is ready.", {"page", "Updates"}, now), row("See ticket 812.", {"ticket", "812"}, now - 60)});
    auto notice = feed.packet(at).value("notice").toObject();
    check(notice.value("text") == "Beta 149 is ready." && notice.value("link") == "page:Updates" && notice.value("linkLabel") == "Updates"
        && notice.value("time") == now && notice.value("others").toArray().at(0).toObject().value("link") == "ticket:812", "the live announcements");
    feed.setNews({});
    check(!feed.packet(at).contains("notice"), "the banner leaves with the last announcement");
    auto old = std::make_unique<QStringListModel>(), fresh = std::make_unique<QStringListModel>();
    feed.followNews(old.get(), [&] { return QVector<Row>{row("Before", {}, now)}; });
    feed.followNews(fresh.get(), [&] { return QVector<Row>{row("Now", {}, now)}; });
    old.reset();
    check(feed.packet(at).value("notice").toObject().value("text") == "Now", "a source that was replaced says nothing");
    fresh.reset();
    check(!feed.packet(at).contains("notice"), "the announcements leave with their source");
    QString found;
    feed.findBlock(2, [&](const QString& hash) { found = hash; });
    check(wait([&] { return !found.isEmpty(); }) && found == QString(64, '2'), "the block of a height is read beside the interface");

    feed.candidates({QJsonObject{{"gap", 1200}, {"lower_prime", "148000000000000000003"}}, QJsonObject{{"gap", 1666}, {"lower_prime", "148000000000000000003"}}});
    const auto candidate = feed.packet(at).value("candidate").toObject();
    check(candidate.value("gap") == 1666 && std::abs(candidate.value("merit").toDouble() - 1666 / std::log(1.48e20)) < 1e-6, "the best gap to submit");

    // Refresh answers once every reading has answered.
    check(!feed.packet(at).contains("refreshed"), "nothing was refreshed");
    feed.refresh();
    check(walletReads == 2, "the wallet is read again");
    check(!feed.packet(at).contains("refreshed"), "the wallet has not answered yet");

    feed.show(false, false);
    const int before = told;
    feed.head(QString(64, 'd'), 5, at, 8, "UP TO DATE");
    QCoreApplication::processEvents();
    check(told == before, "a hidden Home is told nothing");

    HomeFeed light;
    light.fullNode = false;
    light.show(true, false);
    light.receiveTickets({QJsonArray{midnight + 10, 7}, QJsonArray{midnight - 90000, 5}, QJsonArray{midnight - 200000, 3}});
    const auto lightSpans = light.packet(at).value("chain").toObject().value("spans").toArray();
    check(lightSpans.at(0).toObject().value("ranges") == 7 && lightSpans.at(1).toObject().value("ranges") == 5
        && lightSpans.at(2).toObject().value("ranges") == 15, "a Light Miner reads the tickets of its gateway");

    QElapsedTimer clock;
    clock.start();
    for (int i = 0; i < 2000; ++i) feed.packet(at);
    std::cout << "Home packet " << clock.nsecsElapsed() / 2000 / 1000 << " us\n";
    check(clock.elapsed() < 4000, "a packet costs less than 2 ms");
    std::cout << "home-feed: ok\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
