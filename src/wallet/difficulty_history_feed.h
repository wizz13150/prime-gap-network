#pragma once
#include "wallet/difficulty_history.h"
#include <QObject>
#include <QPointer>
#include <functional>
#include <optional>
#include <vector>

namespace pgn::wallet {
// Fills the difficulty archive with the header of every block of the verified
// chain, then publishes the new tip. It walks forward from the last block it
// already holds, so a running node costs two small reads per new block and the
// first run reads the chain once. A branch change is found by walking back from
// the new tip to the last block both branches share.
//
// The feed reads headers only. It never writes to the Core and never guesses:
// a read that fails stops the pass and the last published history stays shown.
class DifficultyHistoryFeed final : public QObject {
public:
    struct Source {
        std::function<void(int height, std::function<void(QString hash, QString error)>)> hashAt;
        std::function<void(const ChainObservation& anchor, const QString& hash,
                           std::function<void(QJsonObject header, QString error, QDateTime observedUtc)>)> header;
    };
    // Headers written per transaction, and the deepest branch change followed
    // back block by block before the chain is simply read again from its start.
    static constexpr std::size_t Batch = 128;
    static constexpr int DeepestFork = 512;

    DifficultyHistoryFeed(DifficultyHistoryStore* store, Source source, QObject* parent = nullptr)
        : QObject(parent), store_(store), source_(std::move(source)) {}

    std::function<void(const DifficultySummary&)> onPublished;
    std::function<void(const QString&)> onError;
    // Blocks stored so far in the running pass, and the height it is heading for.
    std::function<void(qint64 stored, qint64 target)> onProgress;

    bool busy() const { return busy_; }

    void observe(const ChainObservation& tip)
    {
        if (!tip.valid() || tip.tipHash.isEmpty()) return;
        if (busy_) {
            waiting_ = tip;
            return;
        }
        if (published_ && published_->genesis == tip.genesis && published_->tipHash == tip.tipHash.toLower()) return;
        start(tip);
    }

private:
    void start(const ChainObservation& tip)
    {
        busy_ = true;
        ++pass_;
        anchor_ = tip;
        anchor_.tipHash = tip.tipHash.toLower();
        pending_.clear();
        const auto summary = store_->summary(anchor_.genesis);
        if (summary.available && summary.tipHash == anchor_.tipHash && summary.height == anchor_.height) {
            // Already stored by an earlier session: publish it again for this one.
            publish();
            return;
        }
        if (!summary.available || summary.height > anchor_.height) {
            if (summary.available) walkBack(anchor_.tipHash, 0);
            else forward(0);
            return;
        }
        const auto pass = pass_;
        const QPointer<DifficultyHistoryFeed> guard(this);
        source_.hashAt(int(summary.height), [guard, pass, summary](QString hash, QString error) {
            if (!guard || guard->pass_ != pass) return;
            if (!error.isEmpty()) return guard->fail(error);
            if (hash.toLower() == summary.tipHash) guard->forward(summary.height + 1);
            else guard->walkBack(guard->anchor_.tipHash, 0);
        });
    }

    // Read heights from..tip in order; each header's parent is then already stored.
    void forward(qint64 from)
    {
        if (from > anchor_.height) {
            flush(true);
            return;
        }
        const auto pass = pass_;
        const QPointer<DifficultyHistoryFeed> guard(this);
        source_.hashAt(int(from), [guard, pass, from](QString hash, QString error) {
            if (!guard || guard->pass_ != pass) return;
            if (!error.isEmpty()) return guard->fail(error);
            guard->source_.header(guard->anchor_, hash, [guard, pass, from](QJsonObject header, QString error, QDateTime observed) {
                if (!guard || guard->pass_ != pass) return;
                if (!error.isEmpty()) return guard->fail(error);
                if (header.value("height").toInteger(-1) != from) return guard->fail("Core answered a header at another height");
                guard->pending_.push_back({std::move(header), observed});
                if (guard->pending_.size() >= Batch && !guard->flush(false)) return;
                guard->forward(from + 1);
            });
        });
    }

    // Collect the new branch from its tip down to a block the archive already links to genesis.
    void walkBack(const QString& hash, int depth)
    {
        if (const auto known = store_->find(anchor_.genesis, hash); known && known->ancestryComplete) return flushBranch();
        if (depth >= DeepestFork) {
            branch_.clear();
            return forward(0);
        }
        const auto pass = pass_;
        const QPointer<DifficultyHistoryFeed> guard(this);
        source_.header(anchor_, hash, [guard, pass, depth](QJsonObject header, QString error, QDateTime observed) {
            if (!guard || guard->pass_ != pass) return;
            if (!error.isEmpty()) return guard->fail(error);
            const auto previous = header.value("previousblockhash").toString();
            const bool genesis = header.value("height").toInteger(-1) == 0;
            guard->branch_.push_back({std::move(header), observed});
            if (genesis) return guard->flushBranch();
            guard->walkBack(previous, depth + 1);
        });
    }

    void flushBranch()
    {
        pending_.assign(branch_.rbegin(), branch_.rend());
        branch_.clear();
        flush(true);
    }

    bool flush(bool last)
    {
        const auto stored = pending_.empty() ? qint64(-1) : pending_.back().first.value("height").toInteger(-1);
        const auto error = store_->recordMany(anchor_.owner, anchor_.genesis, pending_);
        pending_.clear();
        if (!error.isEmpty()) {
            fail(error);
            return false;
        }
        if (onProgress && stored >= 0) onProgress(stored, anchor_.height);
        if (last) {
            const auto refused = store_->activate(anchor_, anchor_.tipHash);
            if (!refused.isEmpty()) {
                fail(refused);
                return false;
            }
            publish();
        }
        return true;
    }

    void publish()
    {
        published_ = store_->summary(anchor_.genesis);
        const auto summary = *published_;
        finish();
        if (onPublished) onPublished(summary);
    }

    void fail(const QString& error)
    {
        pending_.clear();
        branch_.clear();
        const auto waiting = waiting_.has_value();
        finish();
        // A newer tip is already being read; its result will say what is true now.
        if (!waiting && onError) onError(error);
    }

    void finish()
    {
        busy_ = false;
        if (!waiting_) return;
        const auto next = *waiting_;
        waiting_.reset();
        observe(next);
    }

    DifficultyHistoryStore* store_;
    Source source_;
    ChainObservation anchor_;
    std::optional<ChainObservation> waiting_;
    std::optional<DifficultySummary> published_;
    std::vector<DifficultyHistoryStore::Observation> pending_, branch_;
    quint64 pass_{};
    bool busy_{};
};
}
