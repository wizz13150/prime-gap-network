#pragma once
#include "ui/network_power.h"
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
 const auto cards=snapshot.value("power_now");
 const auto power=" · Network power "+networkPowerText(cards.isDouble()?std::optional<double>(cards.toDouble()):std::nullopt);
 if(!gold)return "Network · Gold block count unavailable"+power;
 auto caption=QString("Network · Gold blocks %1").arg(*gold)+power;
 const auto last=snapshot.value("points").toArray().last().toObject();
 const auto timestamp=last.value("time");
 if(last.value("height").toInteger()<=0||!pgn::wallet::metricInteger(timestamp)||timestamp.toInteger()<=0)return caption;
 const auto end=tipMs>0.?QDateTime::fromMSecsSinceEpoch(qRound64(tipMs),QTimeZone::utc())
                       :QDateTime::fromSecsSinceEpoch(timestamp.toInteger(),QTimeZone::utc());
 if(!end.isValid())return caption;
 const auto date=utc?QLocale::c().toString(end,"d MMM HH:mm")+" UTC":QLocale::c().toString(end.toLocalTime(),"d MMM HH:mm");
 // Said apart from the power: a block may be long to come while every card works.
 return caption+QString(end.secsTo(now)>=std::max<qint64>(600,last.value("window_seconds").toInteger())?" · no block since %1":" · last block %1").arg(date);
}
inline QString networkMetricsTechnicalTip(const QJsonObject& snapshot) {
 const auto height=snapshot.value("height").toInteger(-1);
 return height<0?QString{}:QString("Technical coordination ledger record: %1").arg(height);
}
}
