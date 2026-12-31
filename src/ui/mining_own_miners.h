#pragma once
#include "social/social_data.h"

#include <QDateTime>
#include <QRegularExpression>
#include <QStringList>
#include <algorithm>

namespace pgn::ui {

// The band under the ticket rail: this person's miners on the network today, read from the Social
// leaderboard's "Today" rows that are theirs. No request of its own. Alex, 9 Dec 2026: the GPU that
// mines is on another computer, and this window said 'awaiting assignment' as if nothing mined.
inline QString ownMinerActivity(const QDateTime& last,const QDateTime& nowUtc)
{
 const qint64 s=std::max<qint64>(0,last.secsTo(nowUtc));
 if(s<60)return QStringLiteral("active just now");
 if(s<3600)return QStringLiteral("active %1 min ago").arg(s/60);
 if(s<86400)return QStringLiteral("active %1 h ago").arg(s/3600);
 return QStringLiteral("active %1 d ago").arg(s/86400);
}

inline QString ownMinersText(const QVector<social::Miner>& own,const QDateTime& nowUtc)
{
 if(own.isEmpty())
  return QStringLiteral("No validated ticket of yours in today's ranking yet. Link your computers, in your profile menu, "
                        "brings the cards of another PC to this screen.");
 static const QRegularExpression key(QStringLiteral(" · [0-9a-f]{8}…[0-9a-f]{6}$"));
 const auto bare=[](const social::Miner& miner){return QString(miner.name).remove(key);};
 QStringList parts;
 for(const auto& m:own.mid(0,4)){
  QStringList facts;
  if(m.acceptedGold.value)
   facts<<QStringLiteral("%1 Gold%2").arg(*m.acceptedGold.value,*m.acceptedGold.value==QStringLiteral("1")?QString{}:QStringLiteral("s"));
  if(m.ticketsValidated.value)
   facts<<QStringLiteral("%1 ticket%2 validated").arg(*m.ticketsValidated.value,*m.ticketsValidated.value==QStringLiteral("1")?QString{}:QStringLiteral("s"));
  if(m.lastActivity.value)facts<<ownMinerActivity(*m.lastActivity.value,nowUtc);
  // The key after a name tells two people of the same name apart; his own miners keep it only when they share one.
  const QString plain=bare(m);
  const bool shared=std::count_if(own.cbegin(),own.cend(),[&](const auto& other){return bare(other)==plain;})>1;
  const QString name=m.name.isEmpty()?QStringLiteral("Unnamed miner"):shared?m.name:plain;
  parts<<(facts.isEmpty()?name:name+QStringLiteral(" · ")+facts.join(QStringLiteral(", ")));
 }
 if(own.size()>4)parts<<QStringLiteral("%1 more").arg(own.size()-4);
 return (own.size()==1?QStringLiteral("Your miner on the network today: "):QStringLiteral("Your miners on the network today: "))+parts.join(QStringLiteral("  |  "));
}

}
