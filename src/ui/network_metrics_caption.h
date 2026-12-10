#pragma once
#include "wallet/network_metrics_snapshot.h"
#include <QDateTime>
#include <QTimeZone>
#include <QLocale>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <optional>
namespace pgn::ui {
// A Gold count is useful only when the latest verified metric is bound to the
// same ledger record. The consensus ledger height remains technical metadata.
inline std::optional<qint64> networkGoldCount(const QJsonObject& snapshot) {
 const auto points=snapshot.value("points").toArray();
 if(points.isEmpty())return {};
 const auto last=points.last().toObject();
 const auto ledger=snapshot.value("height").toInteger(-1);
 const auto value=last.value("gold_count");
 const auto gold=value.toInteger(-1);
 if(ledger<0||!value.isDouble()||gold<0||gold>ledger||value.toDouble()!=double(gold)
    ||last.value("height").toInteger(-1)!=ledger
    ||snapshot.value("bestblockhash").toString().isEmpty()
    ||last.value("hash")!=snapshot.value("bestblockhash"))return {};
 return gold;
}
// utc: write the time in UTC, else in this computer's time. tipMs: the newest block's own time when the chart knows it
// (the Core's sample carries the median time past, about an hour behind on a 10-minute chain).
inline QString networkMetricsCaption(const QJsonObject& snapshot,const QString& error,
                                     const QDateTime& now=QDateTime::currentDateTimeUtc(),bool utc=true,double tipMs=-1.) {
 if(!error.isEmpty())return QString("Network metrics unavailable · %1%2").arg(error,
   snapshot.isEmpty()?QString{}:QString(" · last verified snapshot retained"));
 const auto gold=networkGoldCount(snapshot);
 if(!gold)return "Network · Gold block count unavailable · Chain hashrate unavailable";
 auto caption=QString("Network · Gold blocks %1").arg(*gold);
 const auto last=snapshot.value("points").toArray().last().toObject();
 const auto window=last.value("window_seconds").toInteger();
 const auto timestamp=last.value("time");
 const auto positions=last.value("reported_positions");
 if(last.value("height").toInteger()<=0||window<=0||!pgn::wallet::metricInteger(timestamp)
    ||timestamp.toInteger()<=0||!pgn::wallet::metricPositions(positions))
     return caption+" · Chain hashrate unavailable";
 const auto end=tipMs>0.?QDateTime::fromMSecsSinceEpoch(qRound64(tipMs),QTimeZone::utc())
                       :QDateTime::fromSecsSinceEpoch(timestamp.toInteger(),QTimeZone::utc());
 if(!end.isValid())return caption+" · Chain hashrate unavailable";
 const auto age=end.secsTo(now);
 const auto date=utc?QLocale::c().toString(end,"d MMM HH:mm")+" UTC":QLocale::c().toString(end.toLocalTime(),"d MMM HH:mm");
 caption+=QString(age>=window?" · Historical chain hashrate through %1"
                              :" · Chain hashrate through %1").arg(date);
 if(positions.toString()=="0")caption+=" · No positions reported in the latest chain window";
 return caption;
}
inline QString networkMetricsTechnicalTip(const QJsonObject& snapshot) {
 const auto height=snapshot.value("height").toInteger(-1);
 return height<0?QString{}:QString("Technical coordination ledger record: %1").arg(height);
}
}
