#pragma once

// Prime gaps published in the blocks of the current chain.
//
// Every accepted Gold block carries, in an OP_RETURN output of its coinbase,
// the exact winning gap (lower prime and length) of the report that won it.
// It may also carry the near misses (rosette claims) of earlier reports, each
// with its exact gap. These are the only gaps the archive-free Gold chain
// publishes; report bodies stay off the chain.
//
// This file decodes those envelopes strictly and keeps an incremental index of
// them. It verifies nothing about primality: Core already validated each block
// before accepting it. A malformed or unknown envelope is never guessed: the
// block is counted as unreadable and its gaps are left out.
//
// No UI and no Core dependency: blocks arrive through ChainBlockSource, and
// the decoding runs on a worker thread.

#include <QByteArray>
#include <QByteArrayView>
#include <QCryptographicHash>
#include <QDataStream>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QJsonObject>
#include <QObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QString>
#include <QVector>
#include <QtConcurrent/QtConcurrentRun>

#include <boost/multiprecision/cpp_int.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <utility>

namespace pgn::science {

struct PublishedGap {
    enum class Kind { Gold, NearMiss };
    Kind kind = Kind::Gold;
    int height = 0;      // block that published the gap
    QString block;       // hash of that block
    QString request;     // report request, in Core's display byte order
    QString lower;       // exact decimal lower prime
    QString upper;       // lower + gap
    quint64 gap = 0;
};

struct BlockScience {
    enum class Status { Read, NoScience, Unreadable };
    Status status = Status::NoScience;
    QVector<PublishedGap> gaps;  // the Gold gap first, then near misses in block order
    QString problem;             // why the block is unreadable
};

namespace published_gaps_detail {
// Explicit decoding limits. Anything beyond one of them makes the block unreadable.
inline constexpr qsizetype MaxCoinbaseBytes = 16 * 1024 * 1024;
inline constexpr quint64 MaxOutputs = 4096;
inline constexpr quint64 MaxScriptBytes = 4 * 1024 * 1024;  // largest Gold proof push
inline constexpr quint64 MaxInputScriptBytes = 10000;
inline constexpr quint64 MaxWitnessItems = 64;
inline constexpr quint64 MaxSignatureBytes = 10000;
inline constexpr quint64 MaxMembershipSiblings = 64;
inline constexpr quint64 MaxSegmentSiblings = 32;
inline constexpr quint64 MaxNearMisses = 4096;
inline constexpr quint64 MaxClaimSiblings = 64;
inline constexpr qsizetype MaxIntegerBytes = 32;

inline const QByteArray ProofTag("PGNPROOF-UNAPPROVED-1");
inline const QByteArray NearMissTag("PGN-GOLD-ROSETTE-CLAIMS-1");
inline const QByteArray ScienceV1("PGN/SCIENCE-BLOCK/1", 20);  // the terminating zero is part of each domain
inline const QByteArray ScienceV2("PGN/SCIENCE-BLOCK/2", 20);
inline const QByteArray NearMissV1("PGN/GOLD-ROSETTE-CLAIMS/1", 26);
inline const QByteArray NearMissV2("PGN/GOLD-ROSETTE-CLAIMS/2", 26);
inline const QByteArray CertifiedPrefix("PGN certified gap V");

struct Malformed : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// Bounds-checked reading of Core's serialisation (little-endian, compact sizes).
class Reader {
public:
    explicit Reader(QByteArrayView data) : m_data(data) {}

    QByteArrayView take(quint64 size)
    {
        if (size > quint64(m_data.size() - m_at)) throw Malformed("truncated data");
        const auto value = m_data.sliced(m_at, qsizetype(size));
        m_at += qsizetype(size);
        return value;
    }
    quint64 little(int bytes)
    {
        const auto raw = take(quint64(bytes));
        quint64 value = 0;
        for (int i = bytes - 1; i >= 0; --i) value = (value << 8) | quint8(raw[i]);
        return value;
    }
    // Compact size; a value written longer than necessary is refused.
    quint64 count()
    {
        const quint8 first = quint8(take(1)[0]);
        if (first < 253) return first;
        const int bytes = first == 253 ? 2 : first == 254 ? 4 : 8;
        const quint64 value = little(bytes);
        const quint64 smallest = first == 253 ? 253 : first == 254 ? 0x10000 : 0x100000000ULL;
        if (value < smallest) throw Malformed("noncanonical length");
        return value;
    }
    QByteArrayView field(quint64 maximum)
    {
        const auto size = count();
        if (size > maximum) throw Malformed("field over its limit");
        return take(size);
    }
    bool startsWith(const QByteArray& prefix) const { return m_data.sliced(m_at).startsWith(prefix); }
    void domain(const QByteArray& expected)
    {
        if (take(quint64(expected.size())) != QByteArrayView(expected)) throw Malformed("unknown envelope domain");
    }
    void end() const
    {
        if (m_at != m_data.size()) throw Malformed("trailing bytes");
    }
    qsizetype remaining() const { return m_data.size() - m_at; }

private:
    QByteArrayView m_data;
    qsizetype m_at = 0;
};

// Core prints a uint256 with its bytes reversed.
inline QString displayHash(QByteArrayView raw)
{
    QByteArray reversed(raw.data(), raw.size());
    std::reverse(reversed.begin(), reversed.end());
    return QString::fromLatin1(reversed.toHex());
}

// A canonical big-endian unsigned integer of at most 32 bytes.
inline boost::multiprecision::cpp_int integer(Reader& reader)
{
    const auto raw = reader.field(MaxIntegerBytes);
    if (!raw.isEmpty() && raw[0] == 0) throw Malformed("noncanonical integer");
    boost::multiprecision::cpp_int value = 0;
    for (const char byte : raw) value = (value << 8) | quint8(byte);
    return value;
}

// "PGN certified gap V1|V2": the lower prime and the gap length come first.
inline std::pair<QString, quint64> certifiedGap(QByteArrayView evidence, QString* upper)
{
    Reader reader(evidence);
    const auto prefix = CertifiedPrefix.size();
    if (evidence.size() < prefix + 2 || !evidence.startsWith(CertifiedPrefix) ||
        (evidence[prefix] != '1' && evidence[prefix] != '2') || evidence[prefix + 1] != '\0')
        throw Malformed("unknown certified gap version");
    reader.take(quint64(prefix + 2));
    const auto lower = integer(reader);
    const auto gap = integer(reader);
    if (lower < 3 || gap <= 0 || gap > (boost::multiprecision::cpp_int(1) << 32)) throw Malformed("impossible gap");
    const boost::multiprecision::cpp_int upperPrime = lower + gap;
    *upper = QString::fromStdString(upperPrime.str());
    return {QString::fromStdString(lower.str()), gap.convert_to<quint64>()};
}

// OP_RETURN <tag> <payload>, with standard push opcodes. Returns the payload
// when the first push is the tag; nothing when the output is not this envelope.
inline std::optional<QByteArrayView> taggedPayload(QByteArrayView script, const QByteArray& tag)
{
    Reader reader(script);
    const auto push = [&reader]() -> QByteArrayView {
        const quint8 op = quint8(reader.take(1)[0]);
        if (op <= 75) return reader.take(op);
        if (op == 0x4c) return reader.take(reader.little(1));
        if (op == 0x4d) return reader.take(reader.little(2));
        if (op == 0x4e) return reader.take(reader.little(4));
        throw Malformed("not a data push");
    };
    if (script.isEmpty() || quint8(script[0]) != 0x6a) return std::nullopt;
    reader.take(1);
    try {
        if (push() != QByteArrayView(tag)) return std::nullopt;
    } catch (const Malformed&) {
        return std::nullopt;  // another OP_RETURN, not ours
    }
    const auto payload = push();  // from here on the envelope is ours: it must be exact
    reader.end();
    return payload;
}

// The coinbase transaction: version, optional witness marker, one input, outputs.
inline QVector<QByteArray> coinbaseOutputs(QByteArrayView raw)
{
    if (raw.size() > MaxCoinbaseBytes) throw Malformed("coinbase over its limit");
    Reader reader(raw);
    reader.take(4);
    const bool witness = raw.size() > 6 && raw[4] == 0 && raw[5] == 1;
    if (witness) reader.take(2);
    if (reader.count() != 1) throw Malformed("a coinbase has exactly one input");
    reader.take(36);
    reader.field(MaxInputScriptBytes);
    reader.take(4);
    const auto outputs = reader.count();
    if (outputs == 0 || outputs > MaxOutputs) throw Malformed("output count over its limit");
    QVector<QByteArray> scripts;
    for (quint64 i = 0; i < outputs; ++i) {
        reader.take(8);
        const auto script = reader.field(MaxScriptBytes);
        scripts.append(QByteArray(script.data(), script.size()));
    }
    if (witness) {
        const auto items = reader.count();
        if (items > MaxWitnessItems) throw Malformed("witness over its limit");
        // A block that opens audits carries their whole evidence here, well past the size of a script.
        for (quint64 i = 0; i < items; ++i) reader.field(quint64(MaxCoinbaseBytes));
    }
    reader.take(4);  // lock time
    reader.end();
    return scripts;
}

// Lower-case hexadecimal of whole bytes. A plain loop: a regular expression gives up on the longer coinbases
// (about 65,000 bytes), and those are the ones that publish the most gaps.
inline bool isHex(const QString& text)
{
    if (text.isEmpty() || text.size() % 2) return false;
    for (const QChar c : text)
        if (!((c >= u'0' && c <= u'9') || (c >= u'a' && c <= u'f'))) return false;
    return true;
}

// The winning gap of a Gold block (Core: ReadLeaderboardWinner).
inline PublishedGap goldGap(QByteArrayView payload)
{
    Reader reader(payload);
    const bool membership = reader.startsWith(ScienceV2);
    reader.domain(membership ? ScienceV2 : ScienceV1);
    PublishedGap gap;
    gap.kind = PublishedGap::Kind::Gold;
    gap.request = displayHash(reader.take(32));
    reader.take(32);  // report root
    reader.field(MaxSignatureBytes);
    if (membership) {
        reader.take(32);  // legacy root
        const auto leaves = reader.little(8);
        if (reader.little(8) >= leaves) throw Malformed("membership index out of range");
    } else {
        reader.field(quint64(payload.size()));  // segment
        reader.little(4);
    }
    const auto siblings = reader.count();
    if (siblings > (membership ? MaxMembershipSiblings : MaxSegmentSiblings)) throw Malformed("too many proof siblings");
    reader.take(siblings * 32);
    if (!membership) reader.little(8);
    const auto evidence = reader.field(quint64(payload.size()));
    reader.end();
    std::tie(gap.lower, gap.gap) = certifiedGap(evidence, &gap.upper);
    return gap;
}

// Near misses claimed in a Gold block (Core: ReadGoldRosetteOutputs).
inline QVector<PublishedGap> nearMisses(QByteArrayView payload)
{
    Reader reader(payload);
    reader.domain(reader.startsWith(NearMissV2) ? NearMissV2 : NearMissV1);
    const auto claims = reader.count();
    if (claims > MaxNearMisses) throw Malformed("too many near misses");
    QVector<PublishedGap> gaps;
    for (quint64 i = 0; i < claims; ++i) {
        PublishedGap gap;
        gap.kind = PublishedGap::Kind::NearMiss;
        gap.request = displayHash(reader.take(32));
        const bool opensRoots = (reader.little(4) >> 31) != 0;
        reader.count();  // claim position, not needed here
        const auto siblings = reader.count();
        if (siblings > MaxClaimSiblings) throw Malformed("too many claim siblings");
        reader.take(siblings * 32);
        reader.field(quint64(payload.size()));  // report evidence
        std::tie(gap.lower, gap.gap) = certifiedGap(reader.field(quint64(payload.size())), &gap.upper);
        if (opensRoots) reader.take(64);
        gaps.append(gap);
    }
    reader.end();
    return gaps;
}
}  // namespace published_gaps_detail

// Decodes the science envelopes of one coinbase transaction (raw bytes).
inline BlockScience decodeCoinbaseScience(QByteArrayView coinbase)
{
    using namespace published_gaps_detail;
    BlockScience science;
    try {
        std::optional<QByteArrayView> proof, claims;
        const auto scripts = coinbaseOutputs(coinbase);
        for (const auto& script : scripts) {
            if (const auto payload = taggedPayload(script, ProofTag)) {
                if (proof) throw Malformed("two Gold proofs in one block");
                proof = payload;
            } else if (const auto payload = taggedPayload(script, NearMissTag)) {
                if (claims) throw Malformed("two near-miss lists in one block");
                claims = payload;
            }
        }
        if (!proof) {
            if (claims) throw Malformed("near misses without a Gold proof");
            return science;  // NoScience
        }
        science.gaps.append(goldGap(*proof));
        if (claims) science.gaps += nearMisses(*claims);
        science.status = BlockScience::Status::Read;
    } catch (const Malformed& error) {
        science = {};
        science.status = BlockScience::Status::Unreadable;
        science.problem = QString::fromLatin1(error.what());
    }
    return science;
}

// ---------------------------------------------------------------------------
// Incremental index of the published gaps.

// One block as the source delivers it: the raw coinbase in hexadecimal.
struct ChainBlock {
    int height = 0;
    QString hash, previous;
    QString coinbaseHex;
    int targetQ16 = -1;  // the block's Gold merit target, merit × 65536 (-1: not given)
};

// Where the blocks come from: a full node's Core, or a test chain.
struct ChainBlockSource {
    std::function<void(std::function<void(int height, QString hash, QString error)>)> tip;
    std::function<void(int height, std::function<void(QString hash, QString error)>)> hashAt;
    std::function<void(int height, std::function<void(ChainBlock block, QString error)>)> blockAt;
};

struct PublishedGapSnapshot {
    QString genesis, tip;
    int height = 0;                  // blocks read, from 1 to height
    QVector<PublishedGap> gaps;      // by height, then block order
    int goldBlocks = 0;
    int blocksWithoutScience = 0;
    QVector<int> unreadableHeights;  // "n blocks with unreadable science data"
    QVector<int> targetsQ16;         // targetsQ16[i]: Gold target of the block at height i + 1, -1 if unknown
};

// Memory bound of the index: at most maxBlocks cached blocks (one hash each)
// and maxGaps decoded gaps (three decimal strings each), about 100 MB at worst.
// Past either bound the read stops with an error and keeps what it has.
struct PublishedGapLimits {
    int maxBlocks = 200000;
    int maxGaps = 250000;
    int batchBlocks = 16;      // blocks fetched, then decoded together on a worker thread
    int maxReorgDepth = 1000;  // deeper than this, the cache restarts from block 1
};

class PublishedGapIndex : public std::enable_shared_from_this<PublishedGapIndex> {
public:
    using Limits = PublishedGapLimits;
    using Progress = std::function<void(int read, int total)>;
    using Done = std::function<void(PublishedGapSnapshot snapshot, QString error)>;

    // keptFile: where the decoded blocks stay between two starts (Alex, 23 Dec 2026: every start read the whole chain
    // again). A block kept there is used only while its hash is the one of the best chain. Empty: memory only.
    static std::shared_ptr<PublishedGapIndex> create(QString genesis, ChainBlockSource source, Limits limits = {},
                                                     QString keptFile = {})
    {
        auto index = std::shared_ptr<PublishedGapIndex>(new PublishedGapIndex(std::move(genesis), std::move(source), limits));
        index->m_keptFile = std::move(keptFile);
        return index;
    }

    // Called once with what the disk kept, before anything is asked of the node.
    std::function<void(PublishedGapSnapshot kept)> onKept;
    // Reads the disk alone, so that the kept gaps show while the node is still starting. A refresh does it otherwise.
    void open()
    {
        if (!m_keptFile.isEmpty() && !m_keptRead) readKept();
    }

    // Reads from the last cached block to the current tip. Cached blocks that
    // left the best chain are dropped first. Returns false if a read is running.
    bool refresh(Progress progress, Done done)
    {
        if (m_done) return false;
        m_progress = std::move(progress);
        m_done = std::move(done);
        m_cancelled = false;
        m_attempts = 3;
        m_keptAt.start();
        ++m_generation;  // replies still due from an earlier read are ignored
        open();
        if (!m_keptReading) start();  // otherwise once the disk is read
        return true;
    }
    // Takes effect at the next block delivered; the blocks already read stay cached.
    void cancel() { m_cancelled = true; }
    bool running() const { return static_cast<bool>(m_done); }

    PublishedGapSnapshot snapshot() const
    {
        PublishedGapSnapshot out;
        out.genesis = m_genesis;
        out.height = int(m_blocks.size());
        out.tip = m_blocks.isEmpty() ? QString() : m_blocks.last().hash;
        for (int i = 0; i < m_blocks.size(); ++i) {
            const auto& science = m_blocks[i].science;
            if (science.status == BlockScience::Status::Unreadable) out.unreadableHeights.append(i + 1);
            else if (science.status == BlockScience::Status::NoScience) ++out.blocksWithoutScience;
            else ++out.goldBlocks;
            out.gaps += science.gaps;
            out.targetsQ16.append(m_blocks[i].targetQ16);
        }
        return out;
    }

private:
    struct CachedBlock {
        QString hash;
        BlockScience science;
        int targetQ16 = -1;
    };
    using Decoded = QVector<std::pair<ChainBlock, BlockScience>>;

    // The kept file: magic, SHA-256 of the body, compressed body. To be raised when the decoding of a block changes.
    inline static const QByteArray KeptMagic = QByteArrayLiteral("PGN-PUBLISHED-GAPS-1");
    static constexpr int KeepEveryMs = 5000;
    static constexpr qint64 MaxKeptBytes = 128LL * 1024 * 1024;

    static QByteArray packKept(const QString& genesis, const QVector<CachedBlock>& blocks)
    {
        QByteArray body;
        QDataStream out(&body, QIODevice::WriteOnly);
        out.setVersion(QDataStream::Qt_6_0);
        out << genesis.toLatin1() << qint32(blocks.size());
        for (const auto& block : blocks) {
            out << block.hash.toLatin1() << qint32(block.targetQ16) << quint8(block.science.status)
                << block.science.problem.toUtf8() << qint32(block.science.gaps.size());
            for (const auto& gap : block.science.gaps)
                out << quint8(gap.kind) << gap.request.toLatin1() << gap.lower.toLatin1() << gap.upper.toLatin1() << gap.gap;
        }
        body = qCompress(body, 1);
        return KeptMagic + QCryptographicHash::hash(body, QCryptographicHash::Sha256) + body;
    }

    // Anything unexpected gives no block at all: the chain is then read again.
    static QVector<CachedBlock> unpackKept(const QString& path, const QString& genesis, const Limits& limits)
    {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly) || file.size() > MaxKeptBytes) return {};
        const auto whole = file.readAll();
        const auto body = whole.mid(KeptMagic.size() + 32);
        if (!whole.startsWith(KeptMagic) || body.size() < 5 ||
            whole.mid(KeptMagic.size(), 32) != QCryptographicHash::hash(body, QCryptographicHash::Sha256)) return {};
        const auto plain = qUncompress(body);
        QDataStream in(plain);
        in.setVersion(QDataStream::Qt_6_0);
        QByteArray chain, hash, problem, request, lower, upper;
        qint32 count = 0, target = 0, gaps = 0;
        quint8 status = 0, kind = 0;
        in >> chain >> count;
        if (in.status() != QDataStream::Ok || QString::fromLatin1(chain) != genesis || count < 0 || count > limits.maxBlocks) return {};
        QVector<CachedBlock> blocks;
        blocks.reserve(count);
        qint64 total = 0;
        for (int i = 0; i < count; ++i) {
            in >> hash >> target >> status >> problem >> gaps;
            if (in.status() != QDataStream::Ok || hash.size() != 64 || status > quint8(BlockScience::Status::Unreadable) ||
                gaps < 0 || (total += gaps) > limits.maxGaps) return {};
            CachedBlock block;
            block.hash = QString::fromLatin1(hash);
            block.targetQ16 = target;
            block.science.status = BlockScience::Status(status);
            block.science.problem = QString::fromUtf8(problem);
            block.science.gaps.reserve(gaps);
            for (int k = 0; k < gaps; ++k) {
                PublishedGap gap;
                in >> kind >> request >> lower >> upper >> gap.gap;
                if (in.status() != QDataStream::Ok || kind > quint8(PublishedGap::Kind::NearMiss)) return {};
                gap.kind = PublishedGap::Kind(kind);
                gap.height = i + 1;
                gap.block = block.hash;
                gap.request = QString::fromLatin1(request);
                gap.lower = QString::fromLatin1(lower);
                gap.upper = QString::fromLatin1(upper);
                block.science.gaps.append(std::move(gap));
            }
            blocks.append(std::move(block));
        }
        return in.atEnd() ? blocks : QVector<CachedBlock>{};
    }

    // The disk is read on a worker thread; the window never waits for it.
    void readKept()
    {
        m_keptRead = m_keptReading = true;
        auto* watcher = new QFutureWatcher<QVector<CachedBlock>>();
        QObject::connect(watcher, &QFutureWatcherBase::finished, watcher, [watcher, weak = weak_from_this()] {
            auto blocks = watcher->result();
            watcher->deleteLater();
            const auto self = weak.lock();
            if (!self) return;
            self->m_keptReading = false;
            if (self->m_blocks.isEmpty() && !blocks.isEmpty()) {
                self->m_blocks = std::move(blocks);
                self->m_gapCount = 0;
                for (const auto& block : self->m_blocks) self->m_gapCount += int(block.science.gaps.size());
                self->m_keptTip = self->m_blocks.last().hash;
                if (self->onKept) self->onKept(self->snapshot());
            }
            if (self->m_done) self->start();
        });
        watcher->setFuture(QtConcurrent::run([path = m_keptFile, genesis = m_genesis, limits = m_limits] {
            return unpackKept(path, genesis, limits);
        }));
    }

    // Written after each read that brought blocks, also after one cut short: the next start resumes there.
    void keep()
    {
        if (m_keptFile.isEmpty() || m_blocks.isEmpty() || m_blocks.last().hash == m_keptTip || m_writing->exchange(true)) return;
        m_keptTip = m_blocks.last().hash;
        m_keptAt.start();
        (void)QtConcurrent::run([path = m_keptFile, genesis = m_genesis, blocks = m_blocks, writing = m_writing] {
            QDir().mkpath(QFileInfo(path).absolutePath());
            const auto bytes = packKept(genesis, blocks);
            QSaveFile file(path);
            if (bytes.size() <= MaxKeptBytes && file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size()) file.commit();
            writing->store(false);
        });
    }

    PublishedGapIndex(QString genesis, ChainBlockSource source, Limits limits)
        : m_genesis(std::move(genesis)), m_source(std::move(source)), m_limits(limits) {}

    template <typename Function>
    auto guarded(Function function)
    {
        return [weak = weak_from_this(), generation = m_generation, function = std::move(function)](auto&&... values) mutable {
            const auto self = weak.lock();
            if (self && self->m_generation == generation) function(*self, std::forward<decltype(values)>(values)...);
        };
    }

    void start()
    {
        m_source.tip(guarded([](PublishedGapIndex& self, int height, QString hash, QString error) {
            if (self.stopped(error)) return;
            if (height < 0 || hash.isEmpty()) return self.finish(QStringLiteral("The chain tip is unavailable"));
            self.m_tipHeight = height;
            self.m_tipHash = hash;
            if (self.m_blocks.size() > height) self.dropFrom(height + 1);
            self.m_walked = 0;
            self.reconcile();
        }));
    }

    // Walks down from the highest cached block until it is on the best chain.
    void reconcile()
    {
        if (m_blocks.isEmpty()) return readNext();
        const int height = int(m_blocks.size());
        m_source.hashAt(height, guarded([height](PublishedGapIndex& self, QString hash, QString error) {
            if (self.stopped(error)) return;
            if (height != int(self.m_blocks.size())) return self.finish(QStringLiteral("The index changed during the read"));
            if (hash == self.m_blocks.last().hash) return self.readNext();
            self.dropFrom(height);
            if (++self.m_walked > self.m_limits.maxReorgDepth) self.dropFrom(1);
            self.reconcile();
        }));
    }

    void readNext()
    {
        if (m_cancelled) return finish(QStringLiteral("cancelled"));
        const int next = int(m_blocks.size()) + 1;
        if (next > m_tipHeight) {
            if (m_blocks.isEmpty() || m_blocks.last().hash == m_tipHash) return finish({});
            return restart();  // the tip moved while we read
        }
        if (next > m_limits.maxBlocks) return finish(QStringLiteral("The published gap index is full"));
        const int last = std::min({m_tipHeight, next + m_limits.batchBlocks - 1, m_limits.maxBlocks});
        m_batch = QVector<ChainBlock>(last - next + 1);
        fetch(next, last);
    }

    // The blocks of a batch are asked together: one by one, the first reading of the chain took minutes (23 Dec 2026).
    void fetch(int first, int last)
    {
        m_due = last - first + 1;
        const auto generation = m_generation;
        for (int height = first; height <= last && m_done && m_generation == generation; ++height)
            m_source.blockAt(height, guarded([height, first](PublishedGapIndex& self, ChainBlock block, QString error) {
                if (self.stopped(error)) return;
                if (block.height != height) return self.finish(QStringLiteral("The node returned another block"));
                self.m_batch[height - first] = std::move(block);
                if (--self.m_due == 0) self.decode();
            }));
    }

    // Hex conversion and envelope decoding run on a worker thread.
    void decode()
    {
        auto* watcher = new QFutureWatcher<Decoded>();
        QObject::connect(watcher, &QFutureWatcherBase::finished, watcher,
                         [watcher, weak = weak_from_this(), generation = m_generation] {
                             const auto decoded = watcher->result();
                             watcher->deleteLater();
                             const auto self = weak.lock();
                             if (self && self->m_generation == generation && self->m_done) self->append(decoded);
                         });
        watcher->setFuture(QtConcurrent::run([batch = std::move(m_batch)] {
            Decoded decoded;
            for (const auto& block : batch) {
                BlockScience science;
                if (block.coinbaseHex.size() > 2 * published_gaps_detail::MaxCoinbaseBytes ||
                    !published_gaps_detail::isHex(block.coinbaseHex)) {
                    science.status = BlockScience::Status::Unreadable;
                    science.problem = QStringLiteral("coinbase is not hexadecimal");
                } else {
                    science = decodeCoinbaseScience(QByteArray::fromHex(block.coinbaseHex.toLatin1()));
                }
                for (auto& gap : science.gaps) {
                    gap.height = block.height;
                    gap.block = block.hash;
                }
                decoded.append({block, std::move(science)});
            }
            return decoded;
        }));
        m_batch.clear();
    }

    void append(const Decoded& decoded)
    {
        if (m_cancelled) return finish(QStringLiteral("cancelled"));
        for (const auto& [block, science] : decoded) {
            const auto previous = m_blocks.isEmpty() ? m_genesis : m_blocks.last().hash;
            if (block.height != int(m_blocks.size()) + 1) return finish(QStringLiteral("The index changed during the read"));
            if (block.previous != previous) {
                if (m_blocks.isEmpty()) return finish(QStringLiteral("The blocks do not belong to this chain"));
                return restart();  // a reorganisation during the read
            }
            if (m_gapCount + science.gaps.size() > m_limits.maxGaps)
                return finish(QStringLiteral("The published gap index is full"));
            m_gapCount += int(science.gaps.size());
            m_blocks.append({block.hash, science, block.targetQ16});
        }
        if (m_progress) m_progress(int(m_blocks.size()), m_tipHeight);
        if (m_keptAt.hasExpired(KeepEveryMs)) keep();  // closing Horizon loses seconds, not all of it
        readNext();
    }

    void restart()
    {
        if (--m_attempts <= 0) return finish(QStringLiteral("The chain kept changing during the read"));
        start();
    }

    void dropFrom(int height)
    {
        while (m_blocks.size() >= height) {
            m_gapCount -= int(m_blocks.last().science.gaps.size());
            m_blocks.removeLast();
        }
    }

    bool stopped(const QString& error)
    {
        if (!m_done) return true;  // finished meanwhile
        if (!error.isEmpty()) {
            finish(error.left(300));
            return true;
        }
        if (m_cancelled) {
            finish(QStringLiteral("cancelled"));
            return true;
        }
        return false;
    }

    void finish(QString error)
    {
        auto done = std::move(m_done);
        m_done = nullptr;
        m_progress = nullptr;
        m_batch.clear();
        keep();
        if (done) done(snapshot(), std::move(error));
    }

    QString m_genesis;
    ChainBlockSource m_source;
    Limits m_limits;
    QVector<CachedBlock> m_blocks;  // m_blocks[i] is the block at height i + 1
    QVector<ChainBlock> m_batch;
    Progress m_progress;
    Done m_done;
    QString m_tipHash;
    int m_tipHeight = 0, m_walked = 0, m_attempts = 3, m_gapCount = 0, m_generation = 0, m_due = 0;
    bool m_cancelled = false;
    QString m_keptFile, m_keptTip;
    QElapsedTimer m_keptAt;
    bool m_keptRead = false, m_keptReading = false;
    std::shared_ptr<std::atomic_bool> m_writing = std::make_shared<std::atomic_bool>(false);
};

// Merit of a gap, gap / ln(lower), for display. The decimal endpoints stay exact.
inline double gapMerit(const PublishedGap& gap)
{
    const auto lower = boost::multiprecision::cpp_int(gap.lower.toStdString());
    return double(gap.gap) / std::log(lower.convert_to<double>());
}

}  // namespace pgn::science
