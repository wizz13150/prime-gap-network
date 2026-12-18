#pragma once
#include <QLocale>
#include <QString>
#include <cmath>

namespace pgn::ui {
// How hard a pattern is, and how long it should take: the figures every vanity
// generator shows (VanitySearch, vanitygen, Vanity-ETH). Estimates only: Base58
// digits are close to uniform, not exactly.
//
// Each chosen character is one of 58 Base58 symbols. On testnet the character
// right after "tpgn" can only be one of 25 (G to Z without I and O, then a to g:
// the generator's --plan accepts no other, checked 18 Dec 2026). On mainnet all
// 58 follow "PGN".
inline double vanityDifficulty(int prefixChars,int suffixChars,bool testnet){
 double odds=1;
 for(int i=0;i<prefixChars;++i)odds*=(i==0&&testnet)?25.:58.;
 for(int i=0;i<suffixChars;++i)odds*=58.;
 return odds;
}
// Chance that at least one match turned up after `tried` candidates: 1-(1-1/d)^n.
inline double vanityChance(double tried,double difficulty){
 if(difficulty<=1)return 1;
 return -std::expm1(tried*std::log1p(-1/difficulty));
}
// Candidates needed to reach the chance `target` (0 < target < 1).
inline double vanityTriesFor(double target,double difficulty){
 if(difficulty<=1)return 1;
 return std::log1p(-target)/std::log1p(-1/difficulty);
}
// "1 in 195,112"; very large odds in powers of ten.
inline QString vanityCount(double value){
 const QLocale english(QLocale::English);
 if(value<1e12)return english.toString(value,'f',0);
 const int power=int(std::floor(std::log10(value)));
 return QString("%1 × 10^%2").arg(value/std::pow(10.,power),0,'f',1).arg(power);
}
inline QString vanityDuration(double seconds){
 if(!std::isfinite(seconds)||seconds<0)return QString("an unknown time");
 if(seconds<1)return QString("under a second");
 if(seconds<90)return QString("%1 s").arg(std::round(seconds));
 if(seconds<90*60)return QString("%1 min").arg(std::round(seconds/60));
 if(seconds<36*3600)return QString("%1 h").arg(seconds/3600,0,'f',seconds<10*3600?1:0);
 const double days=seconds/86400;
 if(days<730)return QString("%1 days").arg(std::round(days));
 const double years=days/365.25;
 if(years<1000)return QString("%1 years").arg(std::round(years));
 return QString("thousands of years");
}
inline QString vanityRate(double keysPerSecond){
 if(keysPerSecond>=1e6)return QString("%1 Mkey/s").arg(keysPerSecond/1e6,0,'f',2);
 return QString("%1 key/s").arg(vanityCount(keysPerSecond));
}
}
