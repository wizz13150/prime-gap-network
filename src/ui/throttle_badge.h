#pragma once
#include <QHash>
#include <QString>
namespace pgn::ui {
// Observed driver limitation only. A mining enable toggle or an unqualified
// controller must never appear here as evidence of active thermal regulation.
inline QString throttleBadgeLabel(const QString& observedClass){
 static const QHash<QString,QString> words{{QStringLiteral("NONE"),QStringLiteral("FULL SPEED")},{QStringLiteral("THERMAL"),QStringLiteral("SLOWED BY HEAT")},
  {QStringLiteral("POWER/CURRENT"),QStringLiteral("AT ITS POWER LIMIT")},{QStringLiteral("HARDWARE"),QStringLiteral("SLOWED BY ITS HARDWARE")},
  {QStringLiteral("CLOCK/POLICY"),QStringLiteral("AT ITS CLOCK LIMIT")}};
 return words.value(observedClass);  // unread: nothing is said
}
}
