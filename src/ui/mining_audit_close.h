#pragma once

#include "ui/mining_worker_close_guard.h"
#include <QElapsedTimer>
#include <QPointer>
#include <QTimer>
#include <QVariant>
#include <utility>

namespace pgn::ui {

// The ordinary close waits before the worker is asked to stop. Use the
// original close policy (4e636b0) on both desktop platforms. An update
// already has its own bounded drain and persistent mining handoff.
class MiningAuditClose final : public QObject {
public:
    using Read = std::function<void(std::function<void(int)>)>;
    using Notice = std::function<void(const QString&)>;
    using Action = std::function<void()>;

    MiningAuditClose(QObject* window, std::function<bool()> running, Read read,
                     Notice notice, Action close)
        : QObject(window), window_(window), running_(std::move(running)), read_(std::move(read)),
          notice_(std::move(notice)), close_(std::move(close))
    {
        poll_.setInterval(3000);
        connect(&poll_, &QTimer::timeout, this, [this]{ poll(); });
        // Qt calls the newest filter first. Install after the worker stop guard.
        new MiningWorkerCloseGuard(window, [this]{ return ready(); });
    }

    static bool timedOut(qint64 elapsed, qint64 silent)
    {
        return elapsed >= 30*60*1000 || silent >= 3*60*1000;
    }

private:
    qulonglong epoch() const { return window_->property("pgn_worker_close_epoch").toULongLong(); }
    bool update() const { return window_->property("pgn_update_shutdown").toBool(); }
    void reset()
    {
        ++generation_;
        poll_.stop();
        asking_ = released_ = false;
    }
    bool ready()
    {
        if (epoch() != epoch_ || update() || !running_()) reset();
        if (update() || !running_() || released_) return true;
        if (!poll_.isActive()) {
            epoch_ = epoch();
            elapsed_.start();
            silent_.start();
            poll_.start();
            notice_(QStringLiteral("Checking your last audit openings before closing"));
            poll();
        }
        return false;
    }
    bool current(qulonglong generation) const
    {
        return generation_ == generation && epoch_ == epoch() && !update();
    }
    void release()
    {
        poll_.stop();
        released_ = true;
        // Even a synchronous status read must not close inside a Close event.
        QTimer::singleShot(0, this, [this, generation=++generation_]{
            if (current(generation)) close_();
        });
    }
    void poll()
    {
        if (!current(generation_)) { reset(); return; }
        if (!running_()) { release(); return; }
        if (timedOut(elapsed_.elapsed(), silent_.elapsed())) {
            notice_(QStringLiteral("Audit opening not confirmed before the close deadline"));
            release();
            return;
        }
        if (asking_) return;
        asking_ = true;
        read_([self=QPointer<MiningAuditClose>(this), generation=generation_](int pending){
            if (!self || !self->current(generation)) return;
            self->asking_ = false;
            if (pending == 0) { self->release(); return; }
            if (pending > 0) {
                self->silent_.restart();
                self->notice_(QStringLiteral("Sending your audit openings before closing (%1 waiting)").arg(pending));
            } else {
                self->notice_(QStringLiteral("Waiting for this node to confirm your audit openings"));
            }
        });
    }

    QObject* window_;
    std::function<bool()> running_;
    Read read_;
    Notice notice_;
    Action close_;
    QElapsedTimer elapsed_, silent_;
    QTimer poll_;
    qulonglong epoch_{}, generation_{};
    bool asking_{}, released_{};
};
}
