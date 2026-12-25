#pragma once
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QTimer>
#include <QRegularExpression>
#include <QSaveFile>
#include <QThreadPool>
#include <algorithm>
#include <atomic>
#include <functional>
#include <memory>

namespace pgn::ui {
// One range request at a time, independent of the ticket table and its pager.
// Only promote a complete branch. An extension must join the cached tip by hash.
// The complete series is kept on this computer (Alex, 23 Dec 2026: nothing read again from zero at each start, and no
// loading that grows with the chain): the next start draws it at once, then reads only the blocks found since.
class TicketSeriesReader final : public QObject {
public:
    using Reply = std::function<void(QJsonObject, QString)>;
    using Read = std::function<void(int, int, Reply)>;
    Read read;
    std::function<void(QJsonObject)> publish;
    std::function<void(const QString&, const QJsonArray&)> onCommitted;

    // Where the series is kept, and for which chain. Without it nothing is written.
    void keepIn(QString file, QString genesis) { file_ = std::move(file); genesis_ = std::move(genesis); }

    void stop() { ++generation_; active_ = false; pendingWinner_ = 0; }
    // The page started again: it holds nothing any more, the series is still known here.
    void reset() { stop(); onPage_ = false; }

    // The graph is on screen: what is already known shows now, before the node answers.
    void open() {
        if (!cachedTip_.isEmpty()) { present(); return; }
        if (file_.isEmpty() || fileRead_ || !QCoreApplication::instance()) return;
        fileRead_ = reading_ = true;
        const QPointer<TicketSeriesReader> guard(this);
        QThreadPool::globalInstance()->start([guard, app=QCoreApplication::instance(), file=file_, genesis=genesis_] {
            const auto kept = unpack(file, genesis);
            QMetaObject::invokeMethod(app, [guard, kept] {
                if (!guard) return;
                guard->reading_ = false;
                if (!kept.isEmpty() && guard->cachedTip_.isEmpty()) {
                    guard->cachedTip_ = kept.value("tip").toString();
                    guard->cachedHeight_ = kept.value("height").toInt();
                    guard->rows_ = kept.value("blocks").toArray();
                    if (guard->onCommitted) guard->onCommitted(guard->cachedTip_, guard->rows_);
                    if (guard->publish) guard->present();
                }
                if (guard->laterTip_.isEmpty()) return;
                const auto tip = std::exchange(guard->laterTip_, {});
                guard->observe(tip, guard->laterHeight_);
            }, Qt::QueuedConnection);
        });
    }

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
        // The kept series is a moment away: this head is looked at right after it.
        if (reading_) { laterTip_ = tip; laterHeight_ = height; return; }
        stop();
        active_ = true;
        tip_ = tip;
        height_ = height;
        if (tip == cachedTip_ && height == cachedHeight_) {
            present();
            return;
        }
        // New blocks join the graph while it stays on screen; only a graph with nothing to show says it is reading.
        const bool extend = !cachedTip_.isEmpty() && height > cachedHeight_;
        if (!extend) publish({{"action","loading"}});
        else if (!onPage_) present();
        request(0, extend);
    }

    // The kept file, empty unless it is a whole series of this chain.
    static QJsonObject unpack(const QString& path, const QString& genesis) {
        QFile file(path);
        if (genesis.isEmpty() || file.size() <= 0 || file.size() > MostBytes || !file.open(QIODevice::ReadOnly)) return {};
        const auto kept = QJsonDocument::fromJson(file.readAll()).object();
        const auto rows = kept.value("blocks").toArray();
        if (kept.value("schema") != Schema || kept.value("genesis") != genesis || rows.isEmpty() ||
            kept.value("tip").toString().size() != 64 || kept.value("height").toInteger(-1) != rows.size()) return {};
        for (const auto& row : rows) {
            const auto pair = row.toArray();
            if (pair.size() != 2 || pair[0].toInteger() <= 0 || pair[1].toInteger(-1) < 0) return {};
        }
        return kept;
    }

private:
    static constexpr auto Schema = "PGN_TICKET_CURVE_V1";
    static constexpr int PieceRows = 2048;
    static constexpr qint64 MostBytes = 64 * 1024 * 1024;
    bool active_{}, winnerBusy_{}, onPage_{}, fileRead_{}, reading_{};
    quint64 generation_{};
    QString tip_, cachedTip_, file_, genesis_, laterTip_;
    int height_{}, cachedHeight_{}, pendingWinner_{}, laterHeight_{};
    // The complete series and the one being read, newest block first as the node gives them.
    QJsonArray rows_, staged_;
    std::shared_ptr<std::atomic_bool> writing_ = std::make_shared<std::atomic_bool>(false);

    void present() {
        if (onPage_) { publish({{"action","cached"}}); return; }
        onPage_ = true;
        // In the same pieces as a read from the node: one message never carries the whole chain, whatever its length.
        for (int offset = 0; offset == 0 || offset < rows_.size(); offset += PieceRows) {
            QJsonArray piece;
            for (int i = offset; i < std::min(int(rows_.size()), offset + PieceRows); ++i) piece.append(rows_[i]);
            publish({{"action","blocks"},{"tip",cachedTip_},{"height",cachedHeight_},{"offset",offset},{"extend",false},
                     {"done",offset + PieceRows >= rows_.size()},{"blocks",piece}});
        }
    }

    // Beside the interface: a write waits for the disk. One at a time; the next block writes what this one could not.
    void keep() {
        if (file_.isEmpty() || genesis_.isEmpty() || rows_.isEmpty() || writing_->exchange(true)) return;
        QThreadPool::globalInstance()->start([path=file_, writing=writing_, kept=QJsonObject{{"schema",Schema},
                {"genesis",genesis_},{"tip",cachedTip_},{"height",cachedHeight_},{"blocks",rows_}}] {
            const auto bytes = QJsonDocument(kept).toJson(QJsonDocument::Compact);
            QDir().mkpath(QFileInfo(path).path());
            QSaveFile file(path);
            if (bytes.size() <= MostBytes && file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size()) file.commit();
            writing->store(false);
        });
    }

    void request(int offset, bool extend) {
        const int remaining = height_ - offset - (extend ? cachedHeight_ : 0);
        const int limit = qBound(1, remaining, PieceRows);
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
                // The graph on screen is still true, only short of the last blocks.
                if (!extend) publish({{"action","unavailable"}});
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
            if (!offset) staged_ = {};
            for (const auto& row : rows) staged_.append(row);
            if (done) {
                if (extend) for (const auto& row : std::as_const(rows_)) staged_.append(row);
                rows_ = std::exchange(staged_, {});
                cachedTip_ = tip_;
                cachedHeight_ = height_;
                onPage_ = true;
                if (onCommitted) onCommitted(cachedTip_, rows_);
                keep();
            } else {
                QTimer::singleShot(0, this, [this, token, next, extend] {
                    if (token == generation_) request(next, extend);
                });
            }
        });
    }
};
} // namespace pgn::ui
