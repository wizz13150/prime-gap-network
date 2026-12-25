#pragma once
#include <QDateTime>
#include <QHash>
#include <QMutex>
#include <QPair>
#include <QTimeZone>
// One way to write a moment everywhere in Horizon: "2026-12-25 19:58", local time without a label, UTC always named.
namespace pgn::ui {
// The zone of this computer, opened once, and again only when the clock's offset changes. Each opening, and each date
// placed in it, goes through the zone library: a page of 100 tickets opened it 200 times at every drawing and held the
// window (Alex, 22 Dec 2026).
inline QTimeZone localZone(){
    static QMutex guard;static QTimeZone zone;static int offset=0;static bool known=false;
    const int now=QDateTime::currentDateTime().offsetFromUtc();
    const QMutexLocker lock(&guard);
    if(!known||now!=offset||!zone.isValid()){zone=QTimeZone::systemTimeZone();offset=now;known=true;}
    return zone;
}
// "yyyy-MM-dd HH:mm" of a moment in a zone, or with its seconds. Written once for each moment, then kept.
inline QString dateText(qint64 seconds,const QTimeZone& zone,bool withSeconds=false){
    static QMutex guard;static QHash<QPair<QByteArray,qint64>,QPair<QString,QString>> kept;
    const auto key=qMakePair(zone.id(),seconds);
    {const QMutexLocker lock(&guard);const auto found=kept.constFind(key);if(found!=kept.cend())return withSeconds?found->second:found->first;}
    const auto date=QDateTime::fromSecsSinceEpoch(seconds,zone);
    const auto texts=qMakePair(date.toString("yyyy-MM-dd HH:mm"),date.toString("yyyy-MM-dd HH:mm:ss"));
    const QMutexLocker lock(&guard);if(kept.size()>=8192)kept.clear();kept.insert(key,texts);
    return withSeconds?texts.second:texts.first;
}
// The same moment on this computer's clock.
inline QString localDateText(qint64 seconds,bool withSeconds=false){return dateText(seconds,localZone(),withSeconds);}
// The same moment for everybody, named as such.
inline QString utcDateText(qint64 seconds,bool withSeconds=false){
    static const QTimeZone utc("UTC");return dateText(seconds,utc,withSeconds)+QStringLiteral(" UTC");
}
}
