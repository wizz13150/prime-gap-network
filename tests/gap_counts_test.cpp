// Gaps found for each size: every audited range counted once, from the extra corpus or from the miner's own lists, and
// never from a list that is not whole. The corpus is written here with the schema of extra_corpus_store.py.
//   pgn-gap-counts-test
//   pgn-gap-counts-test <disclosures.json> <corpus-v1.sqlite3|-> <miner folder|-> <kept file|->   counts real files, prints the packet
//   … tickets [script,script…]   prints the packets of the tickets instead, with those of these scripts as the own ones
#include "science/gap_counts.h"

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

counts::Sizes expected(const std::vector<Ticket>& tickets)
{
    counts::Sizes sizes;
    for (const auto& ticket : tickets)
        for (const auto& gap : ticket.gaps) ++sizes[gap.size];
    return sizes;
}
void same(const counts::Result& got, const std::vector<Ticket>& tickets, const std::string& what)
{
    require(got.sizes == expected(tickets), what + ": the counts differ");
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

// The four views Robert asked for: one ticket, the miner's own tickets, a range of tickets, the whole project. Every one says
// how many tickets it counts out of how many there are, and a range that is not completed does not pass for one.
void views(const QString& folder)
{
    using View = counts::Choice::View;
    std::vector<Ticket> all;
    for (const int number : {3, 4, 5, 6, 9, 10, 20}) all.emplace_back(number);
    const auto &t3 = all[0], &t4 = all[1], &t5 = all[2], &t9 = all[4];
    counts::Places places{Genesis, folder + "/views.sqlite3", {}, folder + "/views.bin"};
    {
        Db db(places.corpusFile);
        db.schema();
        db.add(1, t3);
        db.add(2, t4);
        db.add(3, t5);
        db.add(4, all[3], 40);  // ticket 6: not whole
        db.add(5, t9);
        db.add(6, all[5]);      // ticket 10: damaged
        db.run("UPDATE centiles SET gaps=X'00' WHERE report=6 AND centile=0");
    }
    const auto check = [](const counts::Selection& got, const std::vector<Ticket>& tickets, qint64 asked, qint64 audited, const std::string& what) {
        qint64 gaps = 0;
        for (const auto& ticket : tickets) gaps += qint64(ticket.gaps.size());
        require(got.sizes == expected(tickets) && got.gaps == gaps, what + ": the counts differ");
        require(got.counted() == qint64(tickets.size()) && got.tickets == asked && got.audited == audited,
                what + ": " + std::to_string(got.counted()) + " counted, " + std::to_string(got.audited) + " audited, " + std::to_string(got.tickets) + " tickets");
    };
    for (const bool again : {false, true}) {  // the second time from the kept file: the lists themselves are gone
        if (again) places.corpusFile.clear();
        const auto got = counts::count(places, chain(all));
        check(got, {t3, t4, t5, t9}, 7, 7, "project");
        check(counts::select(got, {View::Ticket, 4, 0, {}}), {t4}, 1, 1, "ticket");
        check(counts::select(got, {View::Ticket, 7, 0, {}}), {}, 1, 0, "ticket not audited");
        check(counts::select(got, {View::Ticket, 20, 0, {}}), {}, 1, 1, "ticket without a list");
        require(counts::select(got, {View::Ticket, 0, 0, {}}).from == 9, "the ticket proposed is not the last one counted");
        check(counts::select(got, {View::Own, 0, 0, {4, 9, 20, 21}}), {t4, t9}, 4, 3, "own tickets");
        check(counts::select(got, {View::Own, 0, 0, {}}), {}, 0, 0, "nobody's tickets");
        check(counts::select(got, {View::Range, 3, 5, {}}), {t3, t4, t5}, 3, 3, "completed range");
        check(counts::select(got, {View::Range, 4, 9, {}}), {t4, t5, t9}, 6, 4, "range with holes");
        check(counts::select(got, {View::Range, 9, 4, {}}), {}, 0, 0, "range upside down");
        const auto proposed = counts::select(got, {View::Range, 0, 0, {}});
        require(proposed.from == 3 && proposed.to == 6 && proposed.audited == proposed.tickets, "the range proposed is not the longest completed one");
        if (!again) {
            const auto part = counts::select(got, {View::Range, 3, 10, {}});
            require(part.partial == 1 && part.unusable == 1 && part.audited == 6 && part.tickets == 8, "the lists left out are not told");
            const auto packet = counts::packet(part);
            require(packet["tickets"].toInteger() == 8 && packet["from"].toInteger() == 3 && packet["to"].toInteger() == 10 && packet["counted"].toInteger() == 4, "packet of a range");
        }
    }
    require(counts::select(counts::count(places, chain({})), {View::Range, 0, 0, {}}).tickets == 0, "a range is proposed on an empty chain");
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
    const auto packet = counts::packet(got);
    require(packet["counted"].toInteger() == 3 && packet["audited"].toInteger() == 6 && packet["sizes"].toArray().size() == qsizetype(got.sizes.size()), "corpus: packet");

    // Without the chain nothing is audited, and nothing is counted.
    require(counts::count(places, chain({})).counted() == 0, "a list is counted without an audited range");

    // The last hundredth arrives: the range is whole.
    db.add(3, partial, 100, 99);
    same(counts::count(places, view), {whole, partial, other, kept}, "corpus completed");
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
    using View = counts::Choice::View;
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
    for (const auto& [from, to] : {std::pair<qint64, qint64>{1, 3}, {3, 7}, {4, 6}, {8, 500}})
        require(page.audited(from, to) == counts::select(second, {View::Range, from, to, {}}).audited, "tickets: the page and the view of a range disagree");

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
                own["gaps"].toInteger() == counts::select(second, {View::Own, 0, 0, {2, 3, 7, 200, 900}}).gaps, "tickets: those of this person");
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
    if (argc > 5) {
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
        if (argc > 6) {
            mine.emplace();
            const auto scripts = QString::fromLocal8Bit(argv[6]).split(',');
            for (const auto& row : view["rows"].toArray())
                if (scripts.contains(row.toObject()["owner"].toString())) mine->insert(row.toObject()["ticket_number"].toString().toLongLong());
        }
        std::cout << QJsonDocument(counts::ownPacket(got, mine)).toJson(QJsonDocument::Compact).toStdString() << "\n";
        std::cerr << packets.size() << " parts, " << size << " bytes, " << clock.elapsed() << " ms, read back: " << page.held.size() << " tickets\n";
        return 0;
    }
    std::cout << QJsonDocument(counts::packet(got)).toJson(QJsonDocument::Compact).toStdString() << "\n";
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
        views(folder.path());
        tickets(folder.path());
    } catch (const std::exception& error) {
        std::cerr << "FAILED: " << error.what() << "\n";
        return 1;
    }
    std::cout << "gap counts: every audited range once, whole lists only\n";
    return 0;
}
