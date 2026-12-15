#pragma once
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QRegularExpression>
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

    void stop() { ++generation_; active_ = false; pendingWinner_ = 0; }
    void reset() { stop(); cachedTip_.clear(); cachedHeight_ = 0; }

    void winner(int height, const QString& tip) {
        if (!active_ || tip != cachedTip_ || tip != tip_ || height < 1 || height > height_) return;
        if (winnerBusy_) { pendingWinner_ = height; return; }
        const QPointer<TicketSeriesReader> guard(this);
        const auto token = generation_;
        winnerBusy_ = true;
        read(height_ - height, 1, [this, guard, token, height](QJsonObject view, QString error) {
            if (!guard) return;
            winnerBusy_ = false;
            if (pendingWinner_) {
                const int next = pendingWinner_;
                pendingWinner_ = 0;
                QTimer::singleShot(0, this, [this, next, current=generation_] {
                    if (current == generation_) winner(next, tip_);
                });
            }
            if (token != generation_) return;
            const auto state = view.value("state").toObject();
            QString label;
            if (error.isEmpty() && state.value("bestblockhash") == cachedTip_ &&
                state.value("height").toInteger(-1) == cachedHeight_ &&
                view.value("offset").toInteger(-1) == cachedHeight_ - height) {
                const auto script = view.value("winner_script").toString();
                const auto name = view.value("winner_name").toString();
                static const QRegularExpression validScript("^([0-9a-f]{2}){20,128}\\z");
                static const QRegularExpression validName("^[\\p{L}\\p{M}\\p{N} ._'-]{1,48}\\z",
                                                         QRegularExpression::UseUnicodePropertiesOption);
                if (validScript.match(script).hasMatch()) {
                    label = validName.match(name).hasMatch() && !name.trimmed().isEmpty()
                        ? name : script.left(12) + QStringLiteral("…") + script.right(8);
                }
            }
            publish({{"action","winner"},{"tip",cachedTip_},{"height",height},{"label",label}});
        });
    }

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
    bool active_{}, winnerBusy_{};
    quint64 generation_{};
    QString tip_, cachedTip_;
    int height_{}, cachedHeight_{}, pendingWinner_{};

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
