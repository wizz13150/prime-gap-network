#pragma once
#include <QString>
#include <QRegularExpression>
namespace pgn::social {
// Display only. The model, sorting and tooltip keep the original exact integer. Four digits already say the value is
// rounded: no "≈" in front (Alex 20 Dec 2026, 23:40: it came and went from row to row, wanted nowhere).
inline QString leaderboardNumber(const QString& integer){
 if(integer.size()<=12||!QRegularExpression("^[1-9][0-9]+$").match(integer).hasMatch())return integer;
 int exponent=integer.size()-1;auto significant=integer.left(4).toUInt();
 if(integer[4]>='5')++significant;
 if(significant==10000){significant=1000;++exponent;}
 const auto digits=QString::number(significant).rightJustified(4,'0');
 return digits.left(1)+"."+digits.mid(1)+"e"+QString::number(exponent);
}
}
