// Gaps found for each size: every audited range counted once, from the extra corpus or from the miner's own lists, and
// never from a list that is not whole. The corpus is written here with the schema of extra_corpus_store.py.
//   pgn-gap-counts-test
//   pgn-gap-counts-test <disclosures.json> <corpus-v1.sqlite3|-> <miner folder|-> <kept file|-> [script,script…]
//       counts real files and prints the packets of the page, with the tickets of these scripts as the own ones
#include "science/close_gaps.h"

#include <QCoreApplication>
#include <QTemporaryDir>

#include <iostream>

using namespace pgn::science;
namespace counts = pgn::science::gap_counts;
using counts::Integer;

namespace {
void require(bool ok, const std::string& why)
{
    if (!ok) throw std::runtime_error(why);
}
QString hashOf(const QString& text)
{
    return QString::fromLatin1(QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Sha256).toHex());
}
QString decimal(const Integer& value) { return QString::fromStdString(value.str()); }

const QString Genesis = hashOf("chain");
const Integer Origin("150000000000000000000"), Width("250000000000000000");
struct Gap {
    Integer lower;
    quint64 size;
};

// One range of the grid with its report. Nothing here has to be prime: this reader counts, it proves nothing.
struct Ticket {
    int number;
    QString request, owner = "0014ee5fe2c000fae8b2573d4f80fd08e919509a7198", root;
    std::vector<Gap> gaps;
    explicit Ticket(int at, const QString& name = {}) : number(at), request(hashOf("request" + QString::number(at) + name)), root(hashOf("root" + QString::number(at) + name))
    {
        for (int i = 0; i < 100; i += 1 + at % 3)  // some hundredths hold nothing
            gaps.push_back({start() + Width * i / 100 + 1001, quint64(980 + 2 * ((i * 7 + at) % 60))});
        gaps.push_back({start() + Width - 9, quint64(1500 + 2 * at)});  // its last place, a size of its own
    }
    Integer start() const { return Origin + Width * number; }
    Integer end() const { return start() + Width; }
    QJsonObject row() const
    {
        return {{"request", request}, {"start", decimal(start())}, {"end", decimal(end())}, {"owner", owner}, {"report_root", root}, {"ticket_number", QString::number(number)}};
    }
};
QJsonObject chain(const std::vector<Ticket>& tickets)
{
    QJsonArray rows;
    for (const auto& ticket : tickets) rows.append(ticket.row());
    return {{"schema", "PGN_NUMBER_LENS_DISCLOSURES_V1"}, {"rows", rows}};
}

struct Db {
    sqlite3* db{};
    explicit Db(const QString& path) { require(sqlite3_open(path.toUtf8().constData(), &db) == SQLITE_OK, "cannot create the corpus"); }
    ~Db() { sqlite3_close(db); }
    void run(const QString& sql)
    {
        char* error = nullptr;
        if (sqlite3_exec(db, sql.toUtf8().constData(), nullptr, nullptr, &error) != SQLITE_OK) throw std::runtime_error(error ? error : "sql");
    }
    void schema()
    {
        run("CREATE TABLE reports (id INTEGER PRIMARY KEY, physical_request TEXT NOT NULL, owner TEXT NOT NULL, a2 TEXT NOT NULL,"
            " metadata TEXT, UNIQUE (physical_request, owner, a2));"
            "CREATE TABLE chain_links (sequence INTEGER PRIMARY KEY, report INTEGER NOT NULL REFERENCES reports(id), event TEXT NOT NULL);"
            "CREATE TABLE centiles (report INTEGER NOT NULL REFERENCES reports(id), centile INTEGER NOT NULL, gaps BLOB NOT NULL,"
            " PRIMARY KEY (report, centile)) WITHOUT ROWID; PRAGMA journal_mode=WAL;");
    }
    // hundredths: how many of the list are here. The list is cut as the service cuts it.
    void add(int id, const Ticket& ticket, int hundredths = 100, int from = 0)
    {
        if (!from) run(QString("INSERT INTO reports VALUES (%1,'%2','%3','%4',NULL)").arg(id).arg(ticket.request, ticket.owner, ticket.root));
        for (int i = from; i < hundredths; ++i) {
            QByteArray blob;
            for (const auto& gap : ticket.gaps) {
                if (gap.lower < ticket.start() + Width * i / 100 || gap.lower >= ticket.start() + Width * (i + 1) / 100) continue;
                const auto place = counts::detail::place(gap.lower);
                blob.append(reinterpret_cast<const char*>(place.data()), 16);
                char size[8];
                qToBigEndian(gap.size, size);
                blob.append(size, 8);
            }
            run(QString("INSERT INTO centiles VALUES (%1,%2,X'%3')").arg(id).arg(i).arg(QString::fromLatin1(blob.toHex())));
        }
    }
};

QByteArray gzip(const QByteArray& plain)
{
    z_stream stream{};
    require(deflateInit2(&stream, 6, Z_DEFLATED, 16 + MAX_WBITS, 8, Z_DEFAULT_STRATEGY) == Z_OK, "zlib");
    QByteArray out(qsizetype(deflateBound(&stream, uLong(plain.size()))) + 64, Qt::Uninitialized);
    stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(plain.constData()));
    stream.avail_in = uInt(plain.size());
    stream.next_out = reinterpret_cast<Bytef*>(out.data());
    stream.avail_out = uInt(out.size());
    require(deflate(&stream, Z_FINISH) == Z_STREAM_END, "zlib");
    out.truncate(qsizetype(stream.total_out));
    deflateEnd(&stream);
    return out;
}
void write(const QString& path, const QByteArray& bytes)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    require(file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size(), "cannot write " + path.toStdString());
}
QByteArray read(const QString& path)
{
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "cannot read " + path.toStdString());
    return file.readAll();
}

// The three files a miner leaves of its own report: sealed report, receipt of the short report, complete list.
QString mine(const QString& root, const Ticket& ticket, const QString& policy = "POINTWISE_RETAINED_MERIT_21", int lost = 0)
{
    const auto name = counts::detail::ticketFolder(ticket.request), folder = root + "/tickets/" + name;
    std::array<int, 100> per{};
    QByteArray list = QJsonDocument(QJsonObject{{"schema", "PGN_LOCAL_SCIENTIFIC_GAPS_V1"}, {"ticket_id", name}, {"start", decimal(ticket.start())},
                                                {"end", decimal(ticket.end())}, {"collection_policy", QJsonObject{{"policy_id", policy}}}}).toJson(QJsonDocument::Compact) + "\n";
    int rows = 0;
    QJsonArray best;
    for (const auto& gap : ticket.gaps) {
        ++per[std::size_t(((gap.lower - ticket.start()) * 100 / Width).convert_to<int>())];
        if (best.size() < 100) best.append(QJsonObject{{"lower_prime", decimal(gap.lower)}, {"upper_prime", decimal(gap.lower + gap.size)}, {"gap", qint64(gap.size)}});
        if (rows + lost >= int(ticket.gaps.size())) continue;
        list += QJsonDocument(QJsonArray{decimal(gap.lower), decimal(gap.lower + gap.size), qint64(gap.size), rows, 1, 1, 1, 1}).toJson(QJsonDocument::Compact) + "\n";
        ++rows;
    }
    list += "{\"records\":" + QByteArray::number(rows) + "}\n";
    QJsonArray sealedCounts;
    for (const int n : per) sealedCounts.append(QString::number(n));
    const QJsonObject body{{"schema", "PGN_NETWORK_RANGE_REPORT_V1"}, {"genesis", Genesis}, {"request_id", ticket.request}, {"issue_context", ticket.request}, {"ticket", name},
                           {"computed", QJsonObject{{"schema", "PGN_HORIZON_COMPUTED_REPORT_V1"}, {"ticket_id", name}, {"start", decimal(ticket.start())},
                                                    {"end", decimal(ticket.end())}, {"positions", decimal(Width)}, {"counts", sealedCounts}, {"best", best}}}};
    const auto sealedRoot = QString::fromLatin1(QCryptographicHash::hash(QJsonDocument(body).toJson(QJsonDocument::Compact), QCryptographicHash::Sha256).toHex());
    write(folder + "/network-report.json", QJsonDocument(QJsonObject{{"body", body}, {"report_root", sealedRoot}, {"scientific_accepted", false}}).toJson());
    write(root + "/compact-audits/" + ticket.request + ".json",
          QJsonDocument(QJsonObject{{"genesis", Genesis}, {"request", ticket.request}, {"owner", ticket.owner}, {"report_root", sealedRoot}, {"ticket", name}}).toJson());
    write(folder + "/scientific-gaps.jsonl.gz", gzip(list));
    return folder;
}

using Sizes = std::map<quint64, qint64>;
Sizes expected(const std::vector<Ticket>& tickets)
{
    Sizes sizes;
    for (const auto& ticket : tickets)
        for (const auto& gap : ticket.gaps) ++sizes[gap.size];
    return sizes;
}
void same(const counts::Result& got, const std::vector<Ticket>& tickets, const std::string& what)
{
    Sizes sizes;
    for (const auto& ticket : got.list) for (const auto& [gap, times] : ticket.sizes) sizes[gap] += times;
    require(sizes == expected(tickets), what + ": the counts differ");
    require(got.counted() == qint64(tickets.size()), what + ": " + std::to_string(got.counted()) + " ranges counted, not " + std::to_string(tickets.size()));
    qint64 all = 0;
    for (const auto& ticket : tickets) all += qint64(ticket.gaps.size());
    require(got.gaps == all, what + ": the total differs");
}

void ranges()
{
    // Two reports of one range are one range; a row that overlaps another one without being the same is never read.
    const Ticket a(1), again(1, "again"), b(2);
    auto odd = a.row();
    odd["start"] = decimal(a.start() + 5);
    auto view = chain({a, again, b});
    auto rows = view["rows"].toArray();
    rows.append(odd);
    view["rows"] = rows;
    const auto audited = counts::auditedRanges(view);
    require(audited.ranges.size() == 2 && audited.ranges[0].reports.size() == 2 && audited.overlapping.size() == 1, "the ranges are not joined");

    // A chain that does not write the number of a ticket: its place on the grid, or nothing when the grid is not known.
    auto bare = view;
    rows = QJsonArray{};
    for (const auto& ticket : {a, b}) {
        auto row = ticket.row();
        row.remove("ticket_number");
        rows.append(row);
    }
    bare["rows"] = rows;
    require(counts::auditedRanges(bare).ranges[1].number == 0, "a number is made up without a grid");
    bare["range_origin"] = decimal(Origin);
    bare["ticket_width"] = decimal(Width);
    require(counts::auditedRanges(bare).ranges[0].number == 2 && counts::auditedRanges(bare).ranges[1].number == 3, "the number of a ticket is not its place on the grid");
}

void corpus(const QString& folder)
{
    const Ticket whole(1), twin(1, "twin"), partial(2), other(3), missing(4), second(5, "second"), first(5), stranger(6, "stranger"), shown(6);
    counts::Places places{Genesis, folder + "/corpus.sqlite3", {}, {}};
    Db db(places.corpusFile);
    db.schema();
    db.add(1, whole);
    db.add(2, twin);  // the same range, reported and kept a second time
    db.add(3, partial, 99);
    db.add(4, other);
    // The chain shows the report `first` of this request; the corpus keeps the list of another audited report of it.
    auto kept = second;
    kept.request = first.request;
    db.add(5, kept);
    db.run("INSERT INTO chain_links VALUES (1,5,'{}')");
    // The same, but nothing says that this other report was audited.
    auto unknown = stranger;
    unknown.request = shown.request;
    db.add(6, unknown);
    const auto view = chain({whole, twin, partial, other, missing, first, shown});
    auto got = counts::count(places, view);
    same(got, {whole, other, kept}, "corpus");
    require(got.audited == 6 && got.corpus == 3 && got.own == 0 && got.partial == 1 && got.unusable == 0, "corpus: the ranges are not told apart");

    // Without the chain nothing is audited, and nothing is counted.
    require(counts::count(places, chain({})).counted() == 0, "a list is counted without an audited range");

    // The last hundredth arrives: the range is whole.
    db.add(3, partial, 100, 99);
    same(counts::count(places, view), {whole, partial, other, kept}, "corpus completed");

    // A ticket without a Gold is audited under a request of its own; its list is kept under the request of the ticket.
    auto renamed = chain({whole, partial, other});
    auto rows = renamed["rows"].toArray();
    for (int i = 0; i < rows.size(); ++i) {
        auto row = rows[i].toObject();
        row["ticket_request"] = row["request"];
        row["request"] = hashOf("audit" + QString::number(i));
        rows[i] = row;
    }
    renamed["rows"] = rows;
    same(counts::count(places, renamed), {whole, partial, other}, "tickets without a Gold");
}

void damaged(const QString& folder)
{
    const Ticket good(1), wild(2), swapped(3), cut(4);
    Ticket twice(5);
    twice.gaps.insert(twice.gaps.begin(), twice.gaps.front());  // the same gap written twice in its hundredth
    counts::Places places{Genesis, folder + "/damaged.sqlite3", {}, {}};
    {
        Db db(places.corpusFile);
        db.schema();
        db.add(1, good);
        db.add(2, wild);
        db.add(3, swapped);
        db.add(4, cut);
        db.add(5, twice);
        // A size nobody can find, a gap outside its hundredth, a list cut in the middle of a gap.
        db.run("UPDATE centiles SET gaps=X'" + QString::fromLatin1(QByteArray(16, '\0').toHex()) + "00000000000003D4' WHERE report=2 AND centile=0");
        db.run("UPDATE centiles SET gaps=(SELECT gaps FROM centiles WHERE report=3 AND centile=99) WHERE report=3 AND centile=0");
        db.run("UPDATE centiles SET gaps=substr(gaps,1,20) WHERE report=4 AND centile=0");
    }
    auto got = counts::count(places, chain({good, wild, swapped, cut, twice}));
    same(got, {good}, "damaged lists");
    require(got.unusable == 4 && got.partial == 0, "damaged lists are not told");

    // A file that is no database, and none at all.
    write(places.corpusFile, QByteArray(20000, 'x'));
    QFile::remove(places.corpusFile + "-wal");
    got = counts::count(places, chain({good}));
    require(got.counted() == 0 && !got.corpusError.isEmpty(), "a corpus that cannot be read is not told");
    places.corpusFile = folder + "/nowhere.sqlite3";
    got = counts::count(places, chain({good}));
    require(got.counted() == 0 && got.corpusError.isEmpty() && !QFileInfo::exists(places.corpusFile), "a missing corpus is an error, or was created");
}

void own(const QString& folder)
{
    const auto miner = folder + "/miner", card = miner + "/gpu/GPU-1/binding";
    const Ticket light(1), onCard(2), torn(3), older(4), foreign(5), shorter(6), notAudited(7);
    mine(miner, light);
    mine(card, onCard);
    const auto path = mine(miner, torn) + "/scientific-gaps.jsonl.gz";
    const auto bytes = read(path);
    write(path, bytes.left(bytes.size() / 2));
    mine(miner, older, "POINTWISE_RETAINED_MERIT_20_5");
    auto mineOnly = foreign;
    mineOnly.owner = "0014a43236e5c075e6a142aabe34261a32c2a6c857e6";
    mine(miner, mineOnly);        // the audited report of this request belongs to somebody else
    mine(miner, shorter, "POINTWISE_RETAINED_MERIT_21", 1);  // a well formed list, one gap short of its report
    mine(miner, notAudited);
    const auto view = chain({light, onCard, torn, older, foreign, shorter});
    counts::Places places{Genesis, {}, {miner}, {}};
    auto got = counts::count(places, view);
    same(got, {light, onCard}, "own reports");
    require(got.own == 2 && got.corpus == 0 && got.unusable == 4, "own reports: " + std::to_string(got.unusable) + " lists refused");

    // Once its audit is settled, the receipt has another name and says the same.
    const auto receipt = miner + "/compact-audits/" + light.request + ".json";
    require(QFile::rename(receipt, receipt + ".settled"), "the receipt cannot be renamed");
    same(counts::count(places, view), {light, onCard}, "own reports settled");

    // A byte changed inside the archive: refused as well.
    auto changed = bytes;
    changed[changed.size() / 2] = char(changed[changed.size() / 2] ^ 0x20);
    write(path, changed);
    require(counts::count(places, view).unusable == 4, "a changed archive is counted");

    // The same range in the corpus and on the miner is one range, and a damaged corpus list falls back on the miner's.
    places.corpusFile = folder + "/both.sqlite3";
    Db db(places.corpusFile);
    db.schema();
    db.add(1, light);
    db.add(2, onCard);
    db.add(3, torn);
    db.run("UPDATE centiles SET gaps=X'00' WHERE report=2 AND centile=0");
    got = counts::count(places, view);
    same(got, {light, onCard, torn}, "corpus and own reports");
    require(got.corpus == 2 && got.own == 1, "a range is counted from both places");

    // The lists kept for the Lens alone, without the extra corpus: read the same way, each range once.
    places.listsFile = places.corpusFile;
    require(counts::count(places, view).corpus == 2, "a range is counted twice");
    places.corpusFile.clear();
    got = counts::count(places, view);
    same(got, {light, onCard, torn}, "the lists of the Lens");
    require(got.corpus == 2 && got.own == 1, "the lists of the Lens are not read");
}

// The pairs of neighbours and of equal lengths, against every pair tried one by one.
void closeGaps(const QString& folder)
{
    std::vector<Ticket> tickets;
    quint64 seed = 7;
    const auto next = [&seed](quint64 below) { seed = seed * 6364136223846793005ULL + 1442695040888963407ULL; return (seed >> 20) % below; };
    for (const int at : {1, 2, 3, 6, 7, 12}) {  // three stretches: 1-3, 6-7, 12
        Ticket ticket(at);
        std::map<Integer, quint64> places;
        for (int i = 0; i < 400; ++i) places[ticket.start() + Width / 400 * i + next(600000000000000ULL) * 2 + 1] = 980 + 2 * next(40);
        ticket.gaps.clear();
        for (const auto& [lower, size] : places) ticket.gaps.push_back({lower, size});
        ticket.gaps.insert(ticket.gaps.begin() + 5, {ticket.gaps[4].lower + ticket.gaps[4].size, 1040});  // shares a prime with the one before it
        tickets.push_back(ticket);
    }
    counts::Places places{Genesis, folder + "/close.sqlite3", {}, {}};
    Db db(places.corpusFile);
    db.schema();
    for (std::size_t i = 0; i < tickets.size(); ++i) db.add(int(i) + 1, tickets[i]);
    const auto view = chain(tickets);

    for (const quint64 least : {980, 1000, 1030, 1058}) {
        const auto gaps = close_gaps::read(places, view, least);
        std::vector<Gap> all;
        for (const auto& ticket : tickets) for (const auto& gap : ticket.gaps) if (gap.size >= least) all.push_back(gap);
        require(gaps.tickets == 6 && gaps.stretches.size() == 3 && gaps.at.size() == all.size(), "close gaps: the gaps are not all read");
        for (std::size_t i = 0; i < all.size(); ++i) require(gaps.lower(i) == all[i].lower && gaps.size[i] == all[i].size, "close gaps: a gap has moved");
        const auto stretch = [&](const Gap& gap) { const int at = ((gap.lower - Origin) / Width).convert_to<int>(); return at < 4 ? 0 : at < 8 ? 1 : 2; };
        for (const bool same : {false, true}) {
            std::map<quint64, qint64> howMany;
            for (const auto& gap : all) ++howMany[gap.size];
            qint64 pairs = 0;
            std::array<std::array<qint64, 3>, 2> beyond{};
            std::array<std::pair<double, std::string>, 2> worst{{{1, {}}, {1, {}}}};
            for (std::size_t i = 0; i < all.size(); ++i)
                for (std::size_t j = i + 1; j < all.size(); ++j) {
                    if (same && all[j].size != all[i].size) continue;
                    if (stretch(all[i]) == stretch(all[j])) {
                        ++pairs;
                        const double rate = double(same ? howMany[all[i].size] : qint64(all.size())) / (6 * Width.convert_to<double>());
                        const double reach = rate * ((all[j].lower - all[i].lower - all[i].size).convert_to<double>() + 2);
                        for (const int side : {0, 1}) {
                            const double chance = side ? std::exp(-reach) : -std::expm1(-reach);
                            for (int k = 0; k < 3; ++k) beyond[side][k] += chance <= std::erfc((3 + k) / std::sqrt(2.0)) / 2;
                            if (chance < worst[side].first) worst[side] = {chance, all[i].lower.str()};
                        }
                    }
                    break;
                }
            std::map<quint16, qint64> sizes;
            const auto got = same ? close_gaps::sameLength(gaps, 250, sizes) : close_gaps::neighbours(gaps, 250);
            require(got.pairs == pairs, "close gaps: the pairs are not those of a plain count");
            for (const int side : {0, 1}) {
                const auto& here = side ? got.far : got.close;
                require(here.counts == beyond[side], "close gaps: the pairs out of the norm are not counted right");
                require(beyond[side][0] == 0 || (!here.worst.empty() && gaps.lower(here.worst[0].first).str() == worst[side].second), "close gaps: another pair is further from the norm");
            }
            if (!same && least == 980) require(got.close.worst.size() >= 1 && got.close.worst[0].distance == 0, "close gaps: two gaps that share a prime are not the closest");
        }
    }
    require(std::abs(close_gaps::sigmaOf(close_gaps::tail(5)) - 5) < 1e-6, "close gaps: a sigma is not its own");
    const QSet<qint64> mine{2, 3};
    require(close_gaps::read(places, view, 1000, &mine).tickets == 2, "close gaps: the tickets chosen are not the ones read");
    require(close_gaps::packet(close_gaps::read(places, chain({}), 1000), 1000)["status"] == "empty", "close gaps: nothing is not told");
}

void resume(const QString& folder)
{
    const Ticket a(1), b(2), c(3);
    counts::Places places{Genesis, folder + "/resume.sqlite3", {}, folder + "/kept/gap-counts.bin"};
    {
        Db db(places.corpusFile);
        db.schema();
        db.add(1, a);
        db.add(2, b);
        db.add(3, c);
    }
    // Stopped before the first range, then in the middle: nothing is lost and nothing is counted twice.
    std::atomic_bool stop = true;
    require(counts::count(places, chain({a, b, c}), &stop).cancelled, "a stopped count says it is complete");
    same(counts::count(places, chain({a, b})), {a, b}, "first count");
    {
        Db db(places.corpusFile);
        db.run("DELETE FROM centiles WHERE report=1");  // what was counted is not read again
    }
    same(counts::count(places, chain({a, b, c})), {a, b, c}, "second count");
    same(counts::count(places, chain({a, b, c})), {a, b, c}, "nothing new");

    // A range left the chain: its gaps leave the counts with it, and nothing else does.
    same(counts::count(places, chain({b, c})), {b, c}, "a range left the chain");
    same(counts::count(places, chain({b, c})), {b, c}, "after a range left the chain");

    // A damaged or foreign file is not believed.
    const auto kept = read(places.keptFile);
    for (const auto& bytes : {kept.left(kept.size() - 7), QByteArray("PGN-GAP-COUNTS-1"), QByteArray(), QByteArray(kept).replace(kept.size() - 9, 1, QByteArray(1, char(kept[kept.size() - 9] ^ 1)))}) {
        write(places.keptFile, bytes);
        same(counts::count(places, chain({b, c})), {b, c}, "damaged kept file");
    }
    write(places.keptFile, kept);
    require(counts::detail::unkeep(places.keptFile, hashOf("another chain")).lines.empty(), "the counts of another chain are believed");
}

// What a page holds after some packets: read here from their description alone, not with the code that writes them.
struct Page {
    struct Row {
        qint64 number;
        QString owner;
        counts::TicketSizes sizes;
        bool operator==(const Row&) const = default;
    };
    std::map<Integer, Row> held;
    QJsonObject last;
    int sent = 0;

    void receive(const QList<QJsonObject>& packets)
    {
        for (qsizetype page = 0; page < packets.size(); ++page) {
            const auto packet = QJsonDocument::fromJson(QJsonDocument(packets[page]).toJson(QJsonDocument::Compact)).object();
            require(packet["page"].toInt() == int(page) && packet["pages"].toInt() == int(packets.size()), "tickets: the parts are not numbered");
            if (page == 0 && packet["reset"].toBool()) held.clear();
            const auto bytes = QByteArray::fromBase64(packet["data"].toString().toLatin1(), QByteArray::AbortOnBase64DecodingErrors);
            const Integer origin(packet["origin"].toString("0").toStdString()), width(packet["width"].toString("0").toStdString());
            qsizetype at = 0;
            const auto whole = [&] {
                quint64 value = 0;
                for (int shift = 0;; shift += 7) {
                    require(at < bytes.size(), "tickets: a part is cut short");
                    const auto byte = quint8(bytes[at++]);
                    value |= quint64(byte & 127) << shift;
                    if (byte < 128) return value;
                }
            };
            qint64 number = 0;
            while (at < bytes.size()) {
                Row row{};
                Integer start;
                if (whole()) {
                    row.number = qint64(whole());
                    const auto size = qsizetype(whole());
                    start = Integer(bytes.mid(at, size).toStdString());
                    at += size;
                } else {
                    row.number = number += qint64(whole());
                    start = origin + width * (number - 1);
                }
                row.owner = packet["owners"].toArray().at(qsizetype(whole())).toString();
                quint64 size = 0;
                for (auto left = whole(); left; --left) {
                    size += 2 * whole();
                    row.sizes.emplace_back(quint16(size), quint32(whole()));
                }
                held[start] = row;
                ++sent;
            }
            last = packet;
        }
        qint64 gaps = 0;
        for (const auto& [start, row] : held) for (const auto& [gap, times] : row.sizes) gaps += times;
        require(last.isEmpty() || (gaps == last["gaps"].toInteger() && qint64(held.size()) == last["counted"].toInteger()), "tickets: their sum is not the total");
    }
    qint64 audited(qint64 from, qint64 to) const
    {
        qint64 n = 0;
        const auto runs = last["runs"].toArray();
        for (qsizetype i = 0; i < runs.size(); i += 2)
            n += std::max<qint64>(0, std::min(to, runs[i].toInteger() + runs[i + 1].toInteger() - 1) - std::max(from, runs[i].toInteger()) + 1);
        return n;
    }
};

void tickets(const QString& folder)
{
    // Numbers of the real grid: the first ticket starts at the origin.
    std::vector<Ticket> all;
    for (const int number : {1, 2, 3, 7, 8, 200}) all.emplace_back(number);
    all[3].owner = "0014a43236e5c075e6a142aabe34261a32c2a6c857e6";
    const auto view = [](const std::vector<Ticket>& tickets) {
        auto out = chain(tickets);
        out["range_origin"] = decimal(Origin + Width);
        out["ticket_width"] = decimal(Width);
        return out;
    };
    counts::Places places{Genesis, folder + "/tickets.sqlite3", {}, folder + "/tickets.bin"};
    {
        Db db(places.corpusFile);
        db.schema();
        for (int i = 0; i < 5; ++i) db.add(i + 1, all[std::size_t(i)]);  // no list of ticket 200
    }
    const auto check = [](const Page& page, const std::vector<Ticket>& tickets, const std::string& what) {
        std::map<Integer, Page::Row> want;
        for (const auto& ticket : tickets) {
            counts::TicketSizes sizes;
            for (const auto& [gap, times] : expected({ticket})) sizes.emplace_back(quint16(gap), quint32(times));
            want[ticket.start()] = {ticket.number, ticket.owner, sizes};
        }
        require(page.held == want, what + ": the page does not hold these tickets");
    };
    const std::vector<Ticket> five(all.begin(), all.begin() + 5), four(all.begin(), all.begin() + 4);
    const auto first = counts::count(places, view(four)), second = counts::count(places, view(all));

    Page page;
    page.receive(counts::ticketPackets(first, nullptr, 1));
    check(page, four, "first sending");
    require(counts::ticketPackets(first, &first, 2).isEmpty(), "tickets: something is sent when nothing changed");
    page.receive(counts::ticketPackets(second, &first, 2));
    check(page, five, "one ticket more");
    require(page.sent == 5 && !page.last["reset"].toBool(), "tickets: those the page holds are sent again");
    require(page.last["audited"].toInteger() == 6 && page.last["counted"].toInteger() == 5 && page.audited(1, 3) == 3 && page.audited(3, 7) == 2 &&
                page.audited(4, 6) == 0 && page.audited(8, 500) == 2, "tickets: the audited ones of a range");

    // One ticket only: a ticket audited without a list changes the numbers, and no list travels.
    page.receive(counts::ticketPackets(counts::count(places, view(five)), &second, 3));
    require(page.sent == 5 && page.last["audited"].toInteger() == 5 && page.audited(200, 200) == 0, "tickets: an audited ticket without a list");

    // A block left the chain, or a ticket changed hands: everything is said again, and nothing old stays.
    page.receive(counts::ticketPackets(first, &second, 4));
    require(page.last["reset"].toBool(), "tickets: a ticket that left the chain stays on the page");
    check(page, four, "a ticket left the chain");
    auto changed = first;
    changed.list[1].owner = all[3].owner;
    page.receive(counts::ticketPackets(changed, &first, 5));
    require(page.last["reset"].toBool() && page.held.size() == 4, "tickets: a ticket that changed hands");

    // Parts of any size, each read alone.
    for (const qsizetype most : {1, 400, 2000}) {
        Page parts;
        const auto packets = counts::ticketPackets(second, nullptr, 1, most);
        require(most > 400 || packets.size() > 1, "tickets: a long sending is not cut");
        parts.receive(packets);
        check(parts, five, "sending in parts");
    }

    // The same after a start, with the lists gone: everything comes from the kept file.
    auto kept = places;
    kept.corpusFile.clear();
    Page again;
    again.receive(counts::ticketPackets(counts::count(kept, view(all)), nullptr, 1));
    check(again, five, "after a start");
    write(places.keptFile, read(places.keptFile).left(300));  // damaged: read again from the lists
    Page repaired;
    repaired.receive(counts::ticketPackets(counts::count(places, view(all)), nullptr, 1));
    check(repaired, five, "after a damaged file");

    // A chain that tells no grid: the start of each ticket is written whole, and a ticket without a number is said.
    auto bare = chain(five);
    auto rows = bare["rows"].toArray();
    auto row = rows[4].toObject();
    row.remove("ticket_number");
    rows[4] = row;
    bare["rows"] = rows;
    Page loose;
    loose.receive(counts::ticketPackets(counts::count(places, bare), nullptr, 1));
    require(loose.held.size() == 5 && loose.held[all[4].start()].number == 0 && loose.held[all[0].start()].number == 1 && loose.last["off_grid"].toInteger() == 1,
            "tickets: a chain without a grid");
    Page nothing;
    nothing.receive(counts::ticketPackets(counts::count(places, chain({})), nullptr, 1));
    require(nothing.held.empty() && nothing.last["runs"].toArray().isEmpty(), "tickets: an empty chain");

    // This person: numbers on several computers and addresses, one of them not audited yet; nobody is not the same as no ticket.
    const auto own = counts::ownPacket(second, QSet<qint64>{2, 3, 7, 200, 900});
    require(own["status"] == "ready" && own["audited"].toInteger() == 4 && own["counted"].toInteger() == 3 && own["runs"].toArray() == QJsonArray{2, 2, 7, 1, 200, 1} &&
                own["gaps"].toInteger() == qint64(all[1].gaps.size() + all[2].gaps.size() + all[3].gaps.size()), "tickets: those of this person");
    require(counts::ownPacket(second, {})["status"] == "unknown" && counts::ownPacket(second, QSet<qint64>{})["status"] == "ready", "tickets: an unknown person");
    require(counts::runs({0, 5, 3, 0, 4, 4, 9}) == QJsonArray{3, 3, 9, 1} && counts::runs({}).isEmpty(), "tickets: runs of numbers");
}

int real(int argc, char** argv)
{
    const auto text = [&](int i) { const auto value = QString::fromLocal8Bit(argv[i]); return value == "-" ? QString() : value; };
    const auto view = QJsonDocument::fromJson(read(text(1))).object();
    QElapsedTimer clock;
    clock.start();
    const auto got = counts::count({view["genesis"].toString(), text(2), text(3).isEmpty() ? QStringList{} : QStringList{text(3)}, text(4)}, view);
    std::cerr << clock.elapsed() << " ms\n";
    clock.restart();
    const auto packets = counts::ticketPackets(got, nullptr, 1);
    Page page;
    page.receive(packets);
    qsizetype size = 0;
    for (const auto& packet : packets) {
        const auto line = QJsonDocument(packet).toJson(QJsonDocument::Compact);
        size += line.size();
        std::cout << line.toStdString() << "\n";
    }
    std::optional<QSet<qint64>> mine;
    if (argc > 5) {
        mine.emplace();
        const auto scripts = QString::fromLocal8Bit(argv[5]).split(',');
        for (const auto& row : view["rows"].toArray())
            if (scripts.contains(row.toObject()["owner"].toString())) mine->insert(row.toObject()["ticket_number"].toString().toLongLong());
    }
    std::cout << QJsonDocument(counts::ownPacket(got, mine)).toJson(QJsonDocument::Compact).toStdString() << "\n";
    std::cerr << packets.size() << " parts, " << size << " bytes, " << clock.elapsed() << " ms, read back: " << page.held.size() << " tickets\n";
    return 0;
}
}  // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    try {
        if (argc >= 5) return real(argc, argv);
        QTemporaryDir folder;
        require(folder.isValid(), "no temporary folder");
        // Folder of request ac6836f3… on the real chain (range 1064 of 551f12d3).
        require(counts::detail::ticketFolder("ac6836f3ab028d809128a97c34cc6821444c6b4917a4a2e6335c275c4502b900") ==
                    "9923f93e76d950a6846eb367b1dfd16bd545a23b13180f0754211acd9d17013a", "the folder of a request is not the miner's");
        ranges();
        corpus(folder.path());
        damaged(folder.path());
        own(folder.path());
        resume(folder.path());
        tickets(folder.path());
        closeGaps(folder.path());
    } catch (const std::exception& error) {
        std::cerr << "FAILED: " << error.what() << "\n";
        return 1;
    }
    std::cout << "gap counts: every audited range once, whole lists only\n";
    return 0;
}
