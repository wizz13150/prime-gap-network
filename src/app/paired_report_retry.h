#pragma once
#include <QHash>
#include <QRandomGenerator>
#include <QString>
#include <QtGlobal>
#include <functional>

namespace pgn::app {
// When Horizon may fetch a paired worker's finished report again.
//
// Each fetch starts a remote process on the paired computer (ssh, then
// PowerShell), so a ticket never has two fetches at once, and after a failed
// attempt the next one waits 1 s, then 2 s, 4 s ... up to one minute. Each wait
// is shortened at random by up to a quarter, so that several tickets do not
// retry in step. A ticket whose report was stored, or which is no longer the
// current one, is forgotten.
class PairedReportRetry {
public:
    static constexpr qint64 FirstWaitMs=1000;
    static constexpr qint64 LongestWaitMs=60000;
    static constexpr qsizetype TicketLimit=64;

    // A random number in [0, bound). Tests replace it.
    std::function<qint64(qint64 bound)> random=[](qint64 bound){
        // The bounds used here stay far below the int range.
        return bound>0?qint64(QRandomGenerator::global()->bounded(int(qMin<qint64>(bound,1<<30)))):qint64(0);
    };

    // True when no fetch of this ticket is running and its wait has elapsed.
    bool mayFetch(const QString& ticket,qint64 nowMs){
        if(attempts_.size()>TicketLimit)attempts_.clear();
        const auto attempt=attempts_.constFind(ticket);
        return attempt==attempts_.cend()||(!attempt->running&&attempt->notBeforeMs<=nowMs);
    }
    void started(const QString& ticket){attempts_[ticket].running=true;}
    // The fetch has ended. stored: its report is now kept on this computer.
    // stillCurrent: the worker still shows this ticket.
    void finished(const QString& ticket,bool stored,bool stillCurrent,qint64 nowMs){
        if(stored||!stillCurrent){attempts_.remove(ticket);return;}
        auto& attempt=attempts_[ticket];
        attempt.running=false;
        attempt.waitMs=attempt.waitMs>0?qMin(attempt.waitMs*2,LongestWaitMs):FirstWaitMs;
        attempt.notBeforeMs=nowMs+attempt.waitMs-random(attempt.waitMs/4+1);
    }
    // The wait chosen after the last failure, before the random shortening; 0 when none.
    qint64 waitMs(const QString& ticket)const{return attempts_.value(ticket).waitMs;}
    bool tracking(const QString& ticket)const{return attempts_.contains(ticket);}

private:
    struct Attempt {qint64 notBeforeMs=0;qint64 waitMs=0;bool running=false;};
    QHash<QString,Attempt> attempts_;
};
}
