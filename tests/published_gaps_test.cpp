// Published gaps: the strict coinbase decoder against real blocks of the
// current Gold chain and malformed envelopes, then the incremental index
// (cache by block hash, reorganisations, cancel, bounds) on a test chain.
#include "science/published_gaps.h"
#include "science/published_gaps_json.h"
#include "wallet/core_block_source.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QTimer>

#ifdef Q_OS_LINUX
#include <sys/resource.h>
#include <unistd.h>
#endif

#include <iostream>
#include <stdexcept>

using namespace pgn::science;
using Status = BlockScience::Status;

namespace {
void require(bool ok, const std::string& why)
{
    if (!ok) throw std::runtime_error(why);
}

// --- Test encoders, written from the Core formats (not from the decoder) ---

QByteArray compact(quint64 value)
{
    QByteArray out;
    const auto little = [&out](quint64 v, int bytes) { for (int i = 0; i < bytes; ++i) out.append(char((v >> (8 * i)) & 0xff)); };
    if (value < 253) out.append(char(value));
    else if (value <= 0xffff) { out.append(char(253)); little(value, 2); }
    else if (value <= 0xffffffffULL) { out.append(char(254)); little(value, 4); }
    else { out.append(char(255)); little(value, 8); }
    return out;
}
QByteArray field(const QByteArray& bytes) { return compact(quint64(bytes.size())) + bytes; }
QByteArray little(quint64 value, int bytes)
{
    QByteArray out;
    for (int i = 0; i < bytes; ++i) out.append(char((value >> (8 * i)) & 0xff));
    return out;
}
QByteArray push(const QByteArray& data)
{
    if (data.size() <= 75) return char(data.size()) + data;
    if (data.size() <= 255) return QByteArray("\x4c", 1) + char(data.size()) + data;
    if (data.size() <= 65535) return QByteArray("\x4d", 1) + little(quint64(data.size()), 2) + data;
    return QByteArray("\x4e", 1) + little(quint64(data.size()), 4) + data;
}
QByteArray opReturn(const QByteArray& tag, const QByteArray& payload) { return QByteArray("\x6a", 1) + push(tag) + push(payload); }

// A version 1 coinbase without witness: one input, the given outputs.
QByteArray coinbase(const QVector<QByteArray>& scripts)
{
    QByteArray out = little(1, 4) + compact(1) + QByteArray(32, '\0') + little(0xffffffff, 4) + field("\x01\x51") +
                     little(0xffffffff, 4) + compact(quint64(scripts.size()));
    for (const auto& script : scripts) out += little(0, 8) + field(script);
    return out + little(0, 4);
}

QByteArray bigEndian(quint64 value)
{
    QByteArray out;
    while (value) { out.prepend(char(value & 0xff)); value >>= 8; }
    return out;
}

struct GoldParts {
    QByteArray lower = bigEndian(1000003);
    QByteArray gap = bigEndian(114);
    char certifiedVersion = '2';
    QByteArray domain = QByteArray("PGN/SCIENCE-BLOCK/2", 20);
    QByteArray signatureField = field(QByteArray(64, 's'));
    quint64 leaves = 4, index = 1, siblings = 2;
};
QByteArray goldPayload(const GoldParts& parts)
{
    const auto evidence = QByteArray("PGN certified gap V") + parts.certifiedVersion + '\0' + field(parts.lower) +
                          field(parts.gap) + QByteArray("proof bytes after the gap");
    return parts.domain + QByteArray(32, '\x11') + QByteArray(32, '\x22') + parts.signatureField + QByteArray(32, '\x33') +
           little(parts.leaves, 8) + little(parts.index, 8) + compact(parts.siblings) + QByteArray(int(32 * parts.siblings), '\x44') +
           field(evidence);
}
const QByteArray ProofTag("PGNPROOF-UNAPPROVED-1");
const QByteArray NearMissTag("PGN-GOLD-ROSETTE-CLAIMS-1");

BlockScience decodeScripts(const QVector<QByteArray>& scripts) { return decodeCoinbaseScience(coinbase(scripts)); }

// --- Real blocks ---

struct Fixture {
    QJsonObject json;
    QByteArray coinbase;
};
QVector<Fixture> fixtures(const QString& folder)
{
    QVector<Fixture> out;
    for (const auto& name : QDir(folder).entryList({"block-*.json"}, QDir::Files, QDir::Name)) {
        QFile file(QDir(folder).filePath(name));
        require(file.open(QIODevice::ReadOnly), "cannot read fixture " + name.toStdString());
        const auto json = QJsonDocument::fromJson(file.readAll()).object();
        out.append({json, QByteArray::fromHex(json.value("coinbase_hex").toString().toLatin1())});
    }
    require(out.size() >= 4, "the four real block fixtures are missing");
    return out;
}

void checkRealBlocks(const QVector<Fixture>& blocks)
{
    int nearMissBlocks = 0;
    for (const auto& block : blocks) {
        const auto where = "block " + std::to_string(block.json.value("height").toInt()) + ": ";
        const auto science = decodeCoinbaseScience(block.coinbase);
        require(science.status == Status::Read, where + "not read: " + science.problem.toStdString());
        const auto expected = block.json.value("expected").toObject();
        const auto gold = expected.value("gold").toObject();
        const auto near = expected.value("near_misses").toArray();
        require(science.gaps.size() == 1 + near.size(), where + "wrong number of gaps");
        const auto same = [&](const PublishedGap& gap, const QJsonObject& want, PublishedGap::Kind kind) {
            using boost::multiprecision::cpp_int;
            return gap.kind == kind && gap.request == want.value("request").toString() &&
                   gap.lower == want.value("lower").toString() && gap.gap == quint64(want.value("gap").toInteger()) &&
                   cpp_int(gap.upper.toStdString()) == cpp_int(gap.lower.toStdString()) + gap.gap;
        };
        require(same(science.gaps[0], gold, PublishedGap::Kind::Gold), where + "Gold gap differs from the Python decoder");
        for (int i = 0; i < near.size(); ++i)
            require(same(science.gaps[i + 1], near[i].toObject(), PublishedGap::Kind::NearMiss), where + "near miss differs");
        if (!near.isEmpty()) ++nearMissBlocks;
        const double merit = gapMerit(science.gaps[0]);
        require(merit > 20 && merit < 40, where + "implausible Gold merit");
    }
    require(nearMissBlocks >= 2 && nearMissBlocks < blocks.size(), "fixtures need blocks with and without near misses");
    // A coinbase of the real chain can be 435,000 bytes: past the 256 KiB bound that once refused it as hex.
    // It stays readable: a block is the unit of the read, and its size is limited by the block weight, not by the chain.
    qsizetype largest = 0;
    for (const auto& block : blocks) largest = std::max(largest, block.coinbase.size() * 2);
    require(largest > 262144, "the fixtures hold no coinbase over 256 KiB of hex");
}

// Real scripts of a block with near misses, to build malformed variants.
QVector<QByteArray> realScripts(const Fixture& block)
{
    return published_gaps_detail::coinbaseOutputs(block.coinbase);
}

void checkMalformed(const Fixture& withNearMisses)
{
    using published_gaps_detail::taggedPayload;
    const auto scripts = realScripts(withNearMisses);
    QByteArray proof, claims;
    QVector<QByteArray> others;
    for (const auto& script : scripts) {
        if (const auto payload = taggedPayload(script, ProofTag)) proof = payload->toByteArray();
        else if (const auto payload = taggedPayload(script, NearMissTag)) claims = payload->toByteArray();
        else others.append(script);
    }
    require(!proof.isEmpty() && !claims.isEmpty(), "the near-miss fixture lost its envelopes");
    const auto rebuilt = decodeScripts(others + QVector<QByteArray>{opReturn(ProofTag, proof), opReturn(NearMissTag, claims)});
    require(rebuilt.status == Status::Read && rebuilt.gaps.size() == decodeCoinbaseScience(withNearMisses.coinbase).gaps.size(),
            "re-encoded real envelopes no longer decode");

    const auto unreadable = [](const BlockScience& science, const char* why) {
        require(science.status == Status::Unreadable && science.gaps.isEmpty() && !science.problem.isEmpty(),
                std::string("accepted: ") + why);
    };
    unreadable(decodeScripts({opReturn(ProofTag, proof.chopped(1))}), "a truncated Gold proof");
    unreadable(decodeScripts({opReturn(ProofTag, proof + 'x')}), "a Gold proof with a trailing byte");
    unreadable(decodeScripts({opReturn(ProofTag, proof), opReturn(NearMissTag, claims.chopped(1))}), "truncated near misses");
    unreadable(decodeScripts({opReturn(ProofTag, proof), opReturn(ProofTag, proof)}), "two Gold proofs");
    unreadable(decodeScripts({opReturn(NearMissTag, claims)}), "near misses without a Gold proof");
    auto unknownVersion = proof;
    unknownVersion[18] = '3';
    unreadable(decodeScripts({opReturn(ProofTag, unknownVersion)}), "an unknown science envelope version");
    unreadable(decodeScripts({QByteArray("\x6a", 1) + push(ProofTag) + QByteArray("\xff", 1)}), "a Gold tag without a data push");
    unreadable(decodeScripts({opReturn(ProofTag, proof) + QByteArray("\x51", 1)}), "a Gold script with a trailing opcode");
    unreadable(decodeCoinbaseScience(withNearMisses.coinbase.chopped(3)), "a truncated coinbase");

    // Synthetic Gold envelopes, one field wrong at a time.
    GoldParts parts;
    const auto good = decodeScripts({opReturn(ProofTag, goldPayload(parts))});
    require(good.status == Status::Read && good.gaps.size() == 1 && good.gaps[0].lower == "1000003" &&
                good.gaps[0].upper == "1000117" && good.gaps[0].gap == 114 &&
                good.gaps[0].request == QString(64, '1'),
            "a well-formed synthetic Gold envelope was refused");
    const auto variant = [&](auto change, const char* why) {
        GoldParts wrong;
        change(wrong);
        unreadable(decodeScripts({opReturn(ProofTag, goldPayload(wrong))}), why);
    };
    variant([](GoldParts& p) { p.lower = QByteArray(1, '\0') + bigEndian(1000003); }, "a lower prime with a leading zero byte");
    variant([](GoldParts& p) { p.gap = {}; }, "a gap of zero");
    variant([](GoldParts& p) { p.lower = bigEndian(2); }, "a lower prime below 3");
    variant([](GoldParts& p) { p.lower = QByteArray(33, '\x01'); }, "an integer over 32 bytes");
    variant([](GoldParts& p) { p.certifiedVersion = '3'; }, "an unknown certified gap version");
    variant([](GoldParts& p) { p.index = p.leaves; }, "a membership index out of range");
    variant([](GoldParts& p) { p.siblings = 65; }, "too many proof siblings");
    variant([](GoldParts& p) { p.signatureField = field(QByteArray(10001, 's')); }, "a signature over its limit");
    variant([](GoldParts& p) { p.signatureField = QByteArray("\xfd\x05\x00", 3) + QByteArray(5, 's'); }, "a noncanonical length");
    variant([](GoldParts& p) { p.domain = QByteArray("PGN/SCIENCE-BLOCK/2", 19); }, "a domain without its terminating zero");

    // Not science at all: other OP_RETURN outputs and plain payments.
    const auto plain = decodeScripts({QByteArray("\x00\x14", 2) + QByteArray(20, 'a'), opReturn("OTHER-TAG", "payload")});
    require(plain.status == Status::NoScience && plain.gaps.isEmpty(), "a block without science was not reported as such");
}

// --- The index on a test chain ---

QString hashOf(const QString& text)
{
    return QString::fromLatin1(QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Sha256).toHex());
}

struct TestChain {
    QString genesis = hashOf("genesis");
    QVector<ChainBlock> blocks;
    int blockReads = 0;
    std::function<void(int height)> beforeBlock;
    QList<std::function<void()>> held;
    bool hold = false;

    void extend(const QByteArray& coinbase, const QString& salt)
    {
        ChainBlock block;
        block.height = int(blocks.size()) + 1;
        block.previous = blocks.isEmpty() ? genesis : blocks.last().hash;
        block.hash = hashOf(block.previous + salt);
        block.coinbaseHex = QString::fromLatin1(coinbase.toHex());
        blocks.append(block);
    }
    void replaceTop(int count, const QByteArray& coinbase, const QString& salt)
    {
        blocks.resize(blocks.size() - count);
        for (int i = 0; i < count; ++i) extend(coinbase, salt + QString::number(i));
    }
    ChainBlockSource source()
    {
        ChainBlockSource source;
        source.tip = [this](auto reply) { reply(int(blocks.size()), blocks.isEmpty() ? genesis : blocks.last().hash, {}); };
        source.hashAt = [this](int height, auto reply) {
            if (height < 1 || height > blocks.size()) reply({}, QStringLiteral("no such block"));
            else reply(blocks[height - 1].hash, {});
        };
        source.blockAt = [this](int height, auto reply) {
            ++blockReads;
            if (beforeBlock) beforeBlock(height);
            if (height < 1 || height > blocks.size()) return reply({}, QStringLiteral("no such block"));
            const auto block = blocks[height - 1];
            if (hold) held.append([reply, block] { reply(block, {}); });
            else reply(block, {});
        };
        return source;
    }
};

struct Outcome {
    PublishedGapSnapshot snapshot;
    QString error;
    int lastRead = 0, lastTotal = 0;
};
Outcome run(PublishedGapIndex& index)
{
    Outcome outcome;
    bool finished = false;
    QEventLoop loop;
    require(index.refresh([&](int read, int total) { outcome.lastRead = read; outcome.lastTotal = total; },
                          [&](PublishedGapSnapshot snapshot, QString error) {
                              outcome.snapshot = std::move(snapshot);
                              outcome.error = std::move(error);
                              finished = true;
                              loop.quit();
                          }),
            "the index refused to start");
    QTimer::singleShot(20000, &loop, &QEventLoop::quit);
    if (!finished) loop.exec();
    require(finished, "the index never finished");
    return outcome;
}

// A block that pays a Gold the chain owed carries the report and the gap, without a proof (Core DuePaymentPayload).
void checkDueGold()
{
    const auto payload = QByteArray("PGN/DUE-GOLD-PAYMENT/1", 23) + QByteArray(32, '\x11') + field(bigEndian(1000003)) + field(bigEndian(114));
    const auto read = decodeScripts({opReturn(ProofTag, payload)});
    require(read.status == Status::Read && read.gaps.size() == 1, "a Gold paid without a claim is not read: " + read.problem.toStdString());
    const auto& gap = read.gaps[0];
    require(gap.kind == PublishedGap::Kind::Gold && gap.lower == "1000003" && gap.upper == "1000117" && gap.gap == 114 &&
            gap.request == QString("11").repeated(32), "a Gold paid without a claim is read wrong");
    require(decodeScripts({opReturn(ProofTag, payload + '\0')}).status == Status::Unreadable, "bytes after an owed Gold are accepted");
    require(decodeScripts({opReturn(ProofTag, payload.chopped(1))}).status == Status::Unreadable, "a cut owed Gold is accepted");
}

void checkIndex(const QVector<Fixture>& real)
{
    const auto plain = coinbase({QByteArray("\x00\x14", 2) + QByteArray(20, 'a')});
    const auto broken = coinbase({opReturn(ProofTag, "not a proof")});
    const int realGaps = [&] { int n = 0; for (const auto& b : real) n += int(decodeCoinbaseScience(b.coinbase).gaps.size()); return n; }();

    TestChain chain;
    for (int i = 0; i < real.size(); ++i) chain.extend(real[i].coinbase, "real" + QString::number(i));
    chain.extend(plain, "plain");
    chain.extend(broken, "broken");
    const int firstTip = int(chain.blocks.size());

    // First read: every block, with unreadable and empty blocks counted apart.
    auto index = PublishedGapIndex::create(chain.genesis, chain.source(), {.batchBlocks = 3});
    auto outcome = run(*index);
    require(outcome.error.isEmpty(), "first read failed: " + outcome.error.toStdString());
    const auto& first = outcome.snapshot;
    require(first.height == firstTip && first.tip == chain.blocks.last().hash, "the index did not reach the tip");
    require(first.goldBlocks == real.size() && first.blocksWithoutScience == 1 &&
                first.unreadableHeights == QVector<int>{firstTip},
            "block counts are wrong");
    require(first.gaps.size() == realGaps && first.gaps[0].height == 1 && first.gaps.last().height == real.size(),
            "gaps or their heights are wrong");
    require(outcome.lastRead == firstTip && outcome.lastTotal == firstTip, "progress did not reach the tip");
    require(chain.blockReads == firstTip, "a block was read twice");

    // Incremental: only the new blocks are read.
    chain.extend(real[1].coinbase, "next1");
    chain.extend(real[0].coinbase, "next2");
    outcome = run(*index);
    require(outcome.error.isEmpty() && outcome.snapshot.height == firstTip + 2, "the incremental read failed");
    require(chain.blockReads == firstTip + 2, "the incremental read re-read cached blocks");

    // Reorganisation: the two top blocks are replaced by three others.
    chain.replaceTop(2, plain, "fork");
    chain.extend(real[3].coinbase, "fork-top");
    outcome = run(*index);
    require(outcome.error.isEmpty() && outcome.snapshot.height == firstTip + 3 && outcome.snapshot.tip == chain.blocks.last().hash,
            "the reorganised chain was not followed");
    require(outcome.snapshot.blocksWithoutScience == 3, "blocks that left the chain are still counted");
    require(chain.blockReads == firstTip + 5, "the reorganisation re-read more than the new branch");

    // A reorganisation during the read is followed, once.
    bool forked = false;
    chain.extend(real[2].coinbase, "late1");
    chain.extend(real[2].coinbase, "late2");
    chain.beforeBlock = [&](int height) {
        if (!forked && height == int(chain.blocks.size())) {
            forked = true;
            chain.replaceTop(2, real[0].coinbase, "late-fork");
        }
    };
    outcome = run(*index);
    chain.beforeBlock = nullptr;
    require(outcome.error.isEmpty() && outcome.snapshot.tip == chain.blocks.last().hash, "a reorganisation during the read was not followed");

    // A chain that never stops changing gives up with an error.
    chain.extend(plain, "restless");
    int salt = 0;
    chain.beforeBlock = [&](int height) {
        if (height == int(chain.blocks.size())) chain.replaceTop(2, plain, "restless" + QString::number(++salt));
    };
    outcome = run(*index);
    chain.beforeBlock = nullptr;
    require(outcome.error == "The chain kept changing during the read", "a restless chain was accepted");

    // Cancel: the blocks already read stay; a later read completes.
    chain.extend(plain, "cancel");
    chain.hold = true;
    bool cancelled = false;
    QString cancelError;
    require(index->refresh({}, [&](PublishedGapSnapshot, QString error) { cancelled = true; cancelError = error; }), "refresh refused");
    QCoreApplication::processEvents();
    require(!chain.held.isEmpty(), "the read did not wait for its blocks");
    index->cancel();
    chain.hold = false;
    auto late = std::exchange(chain.held, {});
    require(late.size() > 1, "the blocks of a batch are asked one by one");
    while (!late.isEmpty()) late.takeLast()();  // the node may answer in any order
    require(cancelled && cancelError == "cancelled" && !index->running(), "cancel did not stop the read");
    outcome = run(*index);
    require(outcome.error.isEmpty() && outcome.snapshot.height == int(chain.blocks.size()), "the read after a cancel failed");

    // Blocks of another chain are refused.
    auto foreign = PublishedGapIndex::create(hashOf("another genesis"), chain.source());
    outcome = run(*foreign);
    require(outcome.error == "The blocks do not belong to this chain" && outcome.snapshot.height == 0, "a foreign chain was accepted");

    // No maximum: the index used to stop at 250,000 gaps, and with it every list and every export.
    {
        auto claims = published_gaps_detail::NearMissV1 + compact(4000);
        const auto evidence = QByteArray("PGN certified gap V2\0", 21) + field(bigEndian(1000003)) + field(bigEndian(114));
        for (int i = 0; i < 4000; ++i) claims += QByteArray(32, '\x55') + little(0, 4) + compact(0) + compact(0) + field({}) + field(evidence);
        const auto full = coinbase({opReturn(ProofTag, goldPayload({})), opReturn(NearMissTag, claims)});
        const auto each = decodeCoinbaseScience(full).gaps.size();
        require(each == 4001, "the made-up block is not read");
        TestChain years;
        while (years.blocks.size() * each <= 260000) years.extend(full, "year");
        auto whole = PublishedGapIndex::create(years.genesis, years.source());
        outcome = run(*whole);
        require(outcome.error.isEmpty() && outcome.snapshot.gaps.size() == years.blocks.size() * each &&
                    outcome.snapshot.gaps.last().height == years.blocks.size(),
                "a long chain is not read to its last gap");
    }

    // A reorganisation deeper than the walk limit restarts from block 1.
    auto shallow = PublishedGapIndex::create(chain.genesis, chain.source(), {.maxReorgDepth = 1});
    require(run(*shallow).error.isEmpty(), "shallow index first read failed");
    const int reads = chain.blockReads;
    const int height = int(chain.blocks.size());
    chain.replaceTop(3, plain, "deep");
    outcome = run(*shallow);
    require(outcome.error.isEmpty() && outcome.snapshot.tip == chain.blocks.last().hash, "a deep reorganisation was not followed");
    require(chain.blockReads - reads == height, "a deep reorganisation did not restart from block 1");
}
// A recorded read of the whole testnet at block 59 (17 Dec 2026). Every block is readable: 23 of them were not,
// because they carry large audit evidence in their witness or a coinbase past 65,000 bytes.
void checkRecordedChain(const QString& path)
{
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "the recorded chain is missing");
    const auto recorded = QJsonDocument::fromJson(qUncompress(file.readAll())).object();
    const auto blocks = recorded.value("blocks").toArray();
    require(blocks.size() == 59, "the recorded chain is not complete");
    ChainBlockSource source;
    source.tip = [&](auto reply) { reply(int(blocks.size()), recorded.value("tip").toString(), {}); };
    source.hashAt = [&](int height, auto reply) { reply(blocks.at(height - 1).toObject().value("hash").toString(), {}); };
    source.blockAt = [&](int height, auto reply) {
        const auto row = blocks.at(height - 1).toObject();
        reply({height, row.value("hash").toString(), row.value("previous").toString(), row.value("coinbase").toString()}, {});
    };
    auto index = PublishedGapIndex::create(recorded.value("genesis").toString(), source);
    const auto outcome = run(*index);
    require(outcome.error.isEmpty() && outcome.snapshot.height == 59, "the recorded chain was not read to its tip");
    require(outcome.snapshot.unreadableHeights.isEmpty(), "real blocks of the chain are refused as unreadable");
    int gold = 0;
    QSet<QString> primes;
    for (const auto& gap : outcome.snapshot.gaps) {
        gold += gap.kind == PublishedGap::Kind::Gold;
        primes.insert(gap.lower);
    }
    require(outcome.snapshot.goldBlocks == 59 && gold == 59 && outcome.snapshot.gaps.size() == 547 && primes.size() == 547,
            "gaps published in the recorded chain are missing");
    require(published_gaps_detail::isHex(QString(400000, 'a')) && !published_gaps_detail::isHex("abc") &&
                !published_gaps_detail::isHex("AB") && !published_gaps_detail::isHex({}),
            "the hexadecimal check is wrong");
}
// What the Number Lens receives and exports: every gap, exact, in bounded pages.
void checkPackets(const QVector<Fixture>& real)
{
    PublishedGapSnapshot snapshot;
    snapshot.genesis = hashOf("genesis");
    snapshot.height = 7;
    for (const auto& block : real) snapshot.gaps += decodeCoinbaseScience(block.coinbase).gaps;
    require(snapshot.gaps.size() > 2, "the real blocks carry gaps");
    const auto packets = publishedGapPackets(snapshot, 4, 300);
    require(packets.size() > 1, "the pages are not bounded");
    int seen = 0;
    for (int i = 0; i < packets.size(); ++i) {
        const auto& packet = packets[i];
        require(packet.value("channel") == "published" && packet.value("source") == "chain" && packet.value("status") == "ready" &&
                    packet.value("generation").toInt() == 4 && packet.value("page").toInt() == i &&
                    packet.value("pages").toInt() == packets.size() && packet.value("meta").toObject().value("height").toInt() == 7,
                "a page of gaps is not identified");
        for (const auto& value : packet.value("rows").toArray()) {
            const auto row = value.toArray();
            const auto& gap = snapshot.gaps[seen++];
            require(row.size() == 5 && row.at(0).toInt(-1) == gap.height &&
                        row.at(1) == (gap.kind == PublishedGap::Kind::Gold ? "gold" : "near") && row.at(2) == gap.request &&
                        row.at(3) == gap.lower && row.at(4).toInteger() == qint64(gap.gap),
                    "a gap changed on its way to the page");
        }
    }
    require(seen == snapshot.gaps.size(), "gaps were lost between the pages");

    const auto& gap = snapshot.gaps.first();
    QBuffer file;
    require(file.open(QIODevice::WriteOnly), "no buffer");
    writePublishedGapsCsv(snapshot, gap.lower, "1000", file);
    const auto csv = file.data();
    require(csv.count("\r\n") == snapshot.gaps.size() + 1 && csv.contains(("\"" + gap.lower + "\",\"" + gap.upper + "\"").toUtf8()) &&
                csv.contains(",\"1\",\"" + gap.request.toUtf8()),
            "the spreadsheet is not complete or not exact");
    require(publishedGapJson(gap, {}, {}).value("lower") == gap.lower && publishedGapJson(gap, {}, {}).value("ticket").toString().isEmpty(),
            "a ticket number was invented without the grid of the chain");
    require(publishedGapPackets({}, 1).size() == 1, "an empty chain must still answer");

    OwnReportScan scan;
    OwnReport report;
    report.request = gap.request;
    report.best.append({gap.lower, gap.upper, gap.gap});
    scan.reports.append(report);
    const auto own = ownGapPackets(scan, 2);
    require(own.size() == 1 && own[0].value("source") == "own" && own[0].value("rows").toArray().at(0).toArray().at(3) == gap.lower,
            "the gaps of this computer are not sent as its own");
}
// The Core adapter answers with an error, never silence, once Core is gone.
void checkCoreAdapter()
{
    const auto source = pgn::wallet::coreBlockSource(nullptr);
    int answered = 0;
    source.tip([&](int height, QString, QString error) { answered += height < 0 && !error.isEmpty(); });
    source.hashAt(1, [&](QString, QString error) { answered += !error.isEmpty(); });
    source.blockAt(1, [&](ChainBlock, QString error) { answered += !error.isEmpty(); });
    require(answered == 3, "the Core block source stayed silent without a Core");
}
}  // namespace

// The blocks read by one start serve the next one (Alex, 23 Dec 2026: every start read the whole chain again).
void checkKept(const QVector<Fixture>& real)
{
    QTemporaryDir folder;
    const auto path = folder.filePath("runtime/published-gaps.bin");
    const auto settle = [] { QThreadPool::globalInstance()->waitForDone(); };
    TestChain chain;
    for (int i = 0; i < 40; ++i) chain.extend(real[i % real.size()].coinbase, "kept" + QString::number(i));
    const auto whole = run(*PublishedGapIndex::create(chain.genesis, chain.source(), {}, path)).snapshot;
    settle();
    require(chain.blockReads == 40 && QFile::exists(path), "the first start did not keep its blocks");
    const auto same = [](const PublishedGapSnapshot& a, const PublishedGapSnapshot& b) {
        if (a.tip != b.tip || a.height != b.height || a.targetsQ16 != b.targetsQ16 || a.unreadableHeights != b.unreadableHeights ||
            a.goldBlocks != b.goldBlocks || a.blocksWithoutScience != b.blocksWithoutScience || a.gaps.size() != b.gaps.size()) return false;
        for (int i = 0; i < a.gaps.size(); ++i) {
            const auto &x = a.gaps[i], &y = b.gaps[i];
            if (x.kind != y.kind || x.height != y.height || x.block != y.block || x.request != y.request || x.lower != y.lower ||
                x.upper != y.upper || x.gap != y.gap) return false;
        }
        return true;
    };

    // A second start shows them before the node is asked anything, then reads the two new blocks only.
    chain.extend(real[1].coinbase, "new1");
    chain.extend(real[0].coinbase, "new2");
    chain.blockReads = 0;
    auto second = PublishedGapIndex::create(chain.genesis, chain.source(), {}, path);
    bool shown = false;
    second->onKept = [&](PublishedGapSnapshot kept) { shown = same(kept, whole) && chain.blockReads == 0; };
    second->open();
    const auto grown = run(*second);  // asked while the disk is still being read
    settle();
    require(shown, "the kept gaps were not shown first, or differ");
    require(grown.error.isEmpty() && grown.snapshot.height == 42 && chain.blockReads == 2, "kept blocks were read again");
    require(same(grown.snapshot, run(*PublishedGapIndex::create(chain.genesis, chain.source())).snapshot), "kept and read gaps differ");

    // Kept blocks that left the chain are dropped.
    chain.replaceTop(3, real[2].coinbase, "fork");
    chain.blockReads = 0;
    auto third = run(*PublishedGapIndex::create(chain.genesis, chain.source(), {}, path));
    settle();
    require(third.error.isEmpty() && third.snapshot.tip == chain.blocks.last().hash && chain.blockReads == 3, "a kept block survived a reorganisation");

    // A damaged file, or the file of another chain, is ignored.
    chain.blockReads = 0;
    QFile file(path);
    require(file.open(QIODevice::ReadWrite) && file.seek(file.size() / 2) && file.write("damaged") == 7, "the file could not be damaged");
    file.close();
    require(run(*PublishedGapIndex::create(chain.genesis, chain.source(), {}, path)).error.isEmpty() && chain.blockReads == 42, "a damaged file was used");
    settle();
#ifdef Q_OS_LINUX
    // A file that announces more blocks than it can hold: the memory they would take is not reserved.
    {
        QByteArray plain;
        QDataStream out(&plain, QIODevice::WriteOnly);
        out.setVersion(QDataStream::Qt_6_0);
        constexpr qint32 announced = 40 << 20;
        out << chain.genesis.toLatin1() << announced;
        plain.append(QByteArray(announced, '\0'));
        const auto body = qCompress(plain, 1);
        require(file.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
                    file.write("PGN-PUBLISHED-GAPS-1" + QCryptographicHash::hash(body, QCryptographicHash::Sha256) + body) > 0, "no oversized file");
        file.close();
        QFile use("/proc/self/statm");
        require(use.open(QIODevice::ReadOnly), "the memory in use is unknown");
        rlimit before{};
        getrlimit(RLIMIT_AS, &before);
        auto tight = before;
        tight.rlim_cur = rlim_t(use.readAll().split(' ').first().toLongLong()) * sysconf(_SC_PAGESIZE) + (rlim_t(1) << 30);
        setrlimit(RLIMIT_AS, &tight);
        chain.blockReads = 0;
        const auto read = run(*PublishedGapIndex::create(chain.genesis, chain.source(), {}, path));
        settle();
        setrlimit(RLIMIT_AS, &before);
        require(read.error.isEmpty() && chain.blockReads == 42, "a file that announces too many blocks was used");
    }
#endif
    TestChain other;
    other.genesis = hashOf("another genesis");
    other.extend(real[0].coinbase, "other");
    const auto foreign = run(*PublishedGapIndex::create(other.genesis, other.source(), {}, path));
    require(foreign.error.isEmpty() && foreign.snapshot.height == 1 && other.blockReads == 1, "the blocks of another chain were used");
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    try {
        require(argc > 1, "usage: pgn-published-gaps-test <folder of real block fixtures>");
        const auto real = fixtures(QString::fromLocal8Bit(argv[1]));
        checkRealBlocks(real);
        checkDueGold();
        const auto withNearMisses = std::find_if(real.begin(), real.end(), [](const Fixture& block) {
            return !block.json.value("expected").toObject().value("near_misses").toArray().isEmpty();
        });
        checkMalformed(*withNearMisses);
        checkIndex(real);
        checkKept(real);
        checkCoreAdapter();
        checkPackets(real);
        if (argc > 2) checkRecordedChain(QString::fromLocal8Bit(argv[2]));
    } catch (const std::exception& failure) {
        std::cerr << "FAIL published gaps: " << failure.what() << "\n";
        return 1;
    }
    std::cout << "PASS published gaps: real Gold blocks decoded like the Python reader, malformed envelopes counted as "
                 "unreadable, incremental index follows reorganisations, cancel and bounds, kept between two starts\n";
    return 0;
}
