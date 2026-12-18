#pragma once
#include <QDateTime>
#include <QFontMetricsF>
#include <QLocale>
#include <QString>
#include <algorithm>
#include <cmath>
#include <functional>
#include <vector>

namespace pgn::ui {
// Alex, 18 Dec 2026: « Les graduations de la difficulté sont superposées ». The network chart took
// one label's width, then shrank the step by 30 % (0e518f85), so at 1 280 px for 36 h it wrote a label
// every 2 h: "17 Dec 03:0017 Dec 05:00...". Same mechanism as c5725755 (details shown only when they
// fit, measured): every label is measured, the step is the first round step whose labels, placed
// exactly as drawn, keep at least 8 px between them. Labels stay short ("03:00"); the date is written
// on the first label and at each change of day only.
struct TimeAxisTick {
 double stamp{};   // UTC instant, a multiple of the step
 QString label;
 double left{},width{};
};

inline constexpr double TimeAxisLabelGapPx=8.;
inline constexpr double TimeAxisLabelPaddingPx=4.;

inline const std::vector<double>& timeAxisRoundStepsMs(){
 static const std::vector<double> steps{
  1e3,5e3,10e3,15e3,30e3,60e3,5*60e3,10*60e3,15*60e3,30*60e3,
  3600e3,2*3600e3,3*3600e3,6*3600e3,12*3600e3,
  86400e3,2*86400e3,7*86400e3,14*86400e3,30*86400e3,91*86400e3,182*86400e3,365*86400e3};
 return steps;
}

// The labels of one candidate step: date only on the first label and when the day changes.
inline std::vector<TimeAxisTick> timeAxisLabels(double minMs,double maxMs,double stepMs,
                                                const std::function<QDateTime(double)>& date){
 std::vector<TimeAxisTick> ticks;
 const double first=std::ceil(minMs/stepMs-1.e-9)*stepMs;
 QDate previousDay;
 for(double stamp=first;stamp<=maxMs&&ticks.size()<512;stamp+=stepMs){
  if(stamp<minMs)continue;
  const auto when=date(stamp);
  const bool newDay=!previousDay.isValid()||when.date()!=previousDay;
  previousDay=when.date();
  const auto c=QLocale::c();
  QString label;
  if(stepMs>=86400e3)label=c.toString(when,"dd MMM");
  else if(newDay)label=c.toString(when,when.time()==QTime(0,0)?"dd MMM":stepMs<60e3?"dd MMM HH:mm:ss":"dd MMM HH:mm");
  else label=c.toString(when,stepMs<60e3?"HH:mm:ss":"HH:mm");
  ticks.push_back({stamp,label,0.,0.});
 }
 return ticks;
}

// Places the labels exactly as the chart draws them: centred on the tick, kept inside [boundLeft, boundRight].
inline bool placeTimeAxisLabels(std::vector<TimeAxisTick>& ticks,double minMs,double maxMs,double plotLeft,double plotWidth,
                                double boundLeft,double boundRight,const QFontMetricsF& metrics){
 const double span=maxMs-minMs;
 double previousRight=-1.e300;
 for(auto& tick:ticks){
  tick.width=metrics.horizontalAdvance(tick.label)+TimeAxisLabelPaddingPx;
  const double x=plotLeft+(tick.stamp-minMs)*plotWidth/span;
  tick.left=std::clamp(x-tick.width/2.,boundLeft,std::max(boundLeft,boundRight-tick.width));
  if(tick.left<previousRight+TimeAxisLabelGapPx)return false;
  previousRight=tick.left+tick.width;
 }
 return true;
}

// The smallest round step whose labels never overlap. Empty when even the largest step cannot fit two labels.
inline std::vector<TimeAxisTick> fitTimeAxisTicks(double minMs,double maxMs,double plotLeft,double plotWidth,
                                                  double boundLeft,double boundRight,const QFontMetricsF& metrics,
                                                  const std::function<QDateTime(double)>& date){
 const double span=maxMs-minMs;
 if(!std::isfinite(span)||span<=0||plotWidth<=0)return {};
 for(const double step:timeAxisRoundStepsMs()){
  if(span/step>256)continue;
  auto ticks=timeAxisLabels(minMs,maxMs,step,date);
  if(ticks.empty())continue;
  if(placeTimeAxisLabels(ticks,minMs,maxMs,plotLeft,plotWidth,boundLeft,boundRight,metrics))return ticks;
 }
 return {};
}
}
