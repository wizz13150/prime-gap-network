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
// The same limit in one sentence, for the bubble of the badge.
inline QString throttleSentence(const QString& observedClass){
 static const QHash<QString,QString> sentences{{QStringLiteral("NONE"),QStringLiteral("Nothing slows this card down.")},
  {QStringLiteral("THERMAL"),QStringLiteral("This card is too hot: its driver lowers its clocks until it cools down.")},
  {QStringLiteral("POWER/CURRENT"),QStringLiteral("This card draws all the power it is allowed: its driver holds its clocks there.")},
  {QStringLiteral("HARDWARE"),QStringLiteral("The card slows itself down to protect its hardware.")},
  {QStringLiteral("CLOCK/POLICY"),QStringLiteral("This card runs at the clock limit it was given.")}};
 return sentences.value(observedClass,QStringLiteral("The driver does not say what limits this card."));
}
}
