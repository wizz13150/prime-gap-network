#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <functional>

namespace pgn::ui {
// One range request at a time, independent of the ticket table and its pager.
// Only promote a complete branch. An extension must join the cached tip by hash.
class TicketSeriesReader final : public QObject {
public:
    using Reply = std::function<void(QJsonObject, QString)>;
    using Read = std::function<void(int, int, Reply)>;
    Read read;
    std::function<void(QJsonObject)> publish;

    void stop() { ++generation_; active_ = false; }
    void reset() { stop(); cachedTip_.clear(); cachedHeight_ = 0; }

    void observe(const QString& tip, int height) {
        if (!read || !publish || tip.isEmpty() || height < 0) return;
        if (active_ && tip == tip_ && height == height_) return;
        stop();
        active_ = true;
        tip_ = tip;
        height_ = height;
        if (tip == cachedTip_ && height == cachedHeight_) {
            publish({{"action","cached"}});
            return;
        }
        publish({{"action","loading"}});
        request(0, !cachedTip_.isEmpty() && height > cachedHeight_);
    }

private:
    bool active_{};
    quint64 generation_{};
    QString tip_, cachedTip_;
    int height_{}, cachedHeight_{};

    void request(int offset, bool extend) {
        const int remaining = height_ - offset - (extend ? cachedHeight_ : 0);
        const int limit = qBound(1, remaining, 2048);
        const auto token = generation_;
        const QPointer<TicketSeriesReader> guard(this);
        read(offset, limit, [this, guard, token, offset, limit, extend](QJsonObject view, QString error) {
            if (!guard || token != generation_) return;
            const auto state = view.value("state").toObject();
            const auto rows = view.value("blocks").toArray();
            if (!error.isEmpty() || state.value("bestblockhash") != tip_ ||
                state.value("height").toInteger(-1) != height_ ||
                view.value("offset").toInteger(-1) != offset ||
                rows.size() != qMin(limit, height_ - offset)) {
                publish({{"action","unavailable"}});
                // A failed read must not restart on every activity poll.
                QTimer::singleShot(20000, this, [this, token] { if (token == generation_) stop(); });
                return;
            }
            const int next = offset + int(rows.size());
            const bool done = next == (extend ? height_ - cachedHeight_ : height_);
            if (done && extend && view.value("previous") != cachedTip_) {
                // A longer competing branch. Replace every point, including
                // chunks already staged for this abandoned extension.
                QTimer::singleShot(0, this, [this, token] { if (token == generation_) request(0, false); });
                return;
            }
            publish({{"action","blocks"},{"tip",tip_},{"height",height_},{"offset",offset},
                     {"extend",extend},{"done",done},{"blocks",rows}});
            if (done) {
                cachedTip_ = tip_;
                cachedHeight_ = height_;
            } else {
                QTimer::singleShot(0, this, [this, token, next, extend] {
                    if (token == generation_) request(next, extend);
                });
            }
        });
    }
};
} // namespace pgn::ui
